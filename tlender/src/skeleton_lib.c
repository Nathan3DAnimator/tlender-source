// The library of source skeletons (skeleton_lib.h, plan item AM14): tables of joint names, parents and roles written
// here from each skeleton's public documentation. Nothing of any of them is copied but the names.
#include "skeleton_lib.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "pose_ref.h"

typedef struct Row {
    const char* name;
    const char* parent; // NULL: the root
    int role;
} Row;

#define L(r) CR_##r##_L
#define R(r) CR_##r##_R
#define O CR_NONE

// Kimodo's compact SOMA skeleton (somaskel30). "LeftLeg" is the thigh and "LeftShin" the shin.
static const Row SOMA30[] = {
    { "Hips", NULL, CR_HIPS },
    { "Spine1", "Hips", CR_SPINE1 },
    { "Spine2", "Spine1", CR_SPINE2 },
    { "Chest", "Spine2", CR_CHEST },
    { "Neck1", "Chest", CR_NECK1 },
    { "Neck2", "Neck1", CR_NECK2 },
    { "Head", "Neck2", CR_HEAD },
    { "Jaw", "Head", CR_JAW },
    { "LeftEye", "Head", CR_EYE_L },
    { "RightEye", "Head", CR_EYE_R },
    { "LeftShoulder", "Chest", L(CLAVICLE) },
    { "LeftArm", "LeftShoulder", L(UPPER_ARM) },
    { "LeftForeArm", "LeftArm", L(FOREARM) },
    { "LeftHand", "LeftForeArm", L(HAND) },
    { "LeftHandThumbEnd", "LeftHand", O },
    { "LeftHandMiddleEnd", "LeftHand", O },
    { "RightShoulder", "Chest", R(CLAVICLE) },
    { "RightArm", "RightShoulder", R(UPPER_ARM) },
    { "RightForeArm", "RightArm", R(FOREARM) },
    { "RightHand", "RightForeArm", R(HAND) },
    { "RightHandThumbEnd", "RightHand", O },
    { "RightHandMiddleEnd", "RightHand", O },
    { "LeftLeg", "Hips", L(THIGH) },
    { "LeftShin", "LeftLeg", L(SHIN) },
    { "LeftFoot", "LeftShin", L(FOOT) },
    { "LeftToeBase", "LeftFoot", L(TOE) },
    { "RightLeg", "Hips", R(THIGH) },
    { "RightShin", "RightLeg", R(SHIN) },
    { "RightFoot", "RightShin", R(FOOT) },
    { "RightToeBase", "RightFoot", R(TOE) },
};

// SMPL (24 joints): a bone is named after the joint it starts at ("L_Knee" is the shin, "L_Hip" the thigh).
static const Row SMPL[] = {
    { "Pelvis", NULL, CR_HIPS },
    { "L_Hip", "Pelvis", L(THIGH) },
    { "R_Hip", "Pelvis", R(THIGH) },
    { "Spine1", "Pelvis", CR_SPINE1 },
    { "L_Knee", "L_Hip", L(SHIN) },
    { "R_Knee", "R_Hip", R(SHIN) },
    { "Spine2", "Spine1", CR_SPINE2 },
    { "L_Ankle", "L_Knee", L(FOOT) },
    { "R_Ankle", "R_Knee", R(FOOT) },
    { "Spine3", "Spine2", CR_CHEST },
    { "L_Foot", "L_Ankle", L(TOE) },
    { "R_Foot", "R_Ankle", R(TOE) },
    { "Neck", "Spine3", CR_NECK1 },
    { "L_Collar", "Spine3", L(CLAVICLE) },
    { "R_Collar", "Spine3", R(CLAVICLE) },
    { "Head", "Neck", CR_HEAD },
    { "L_Shoulder", "L_Collar", L(UPPER_ARM) },
    { "R_Shoulder", "R_Collar", R(UPPER_ARM) },
    { "L_Elbow", "L_Shoulder", L(FOREARM) },
    { "R_Elbow", "R_Shoulder", R(FOREARM) },
    { "L_Wrist", "L_Elbow", L(HAND) },
    { "R_Wrist", "R_Elbow", R(HAND) },
    { "L_Hand", "L_Wrist", O },
    { "R_Hand", "R_Wrist", O },
};

// SMPL-X (55 joints): the 22 of the body, the jaw, the eyes and three joints per finger.
#define SMPLX_HAND(side, S)                                                                                                         \
    { side "_index1", side "_wrist", S(INDEX1) }, { side "_index2", side "_index1", S(INDEX2) }, { side "_index3", side "_index2", S(INDEX3) }, \
    { side "_middle1", side "_wrist", S(MIDDLE1) }, { side "_middle2", side "_middle1", S(MIDDLE2) }, { side "_middle3", side "_middle2", S(MIDDLE3) }, \
    { side "_pinky1", side "_wrist", S(PINKY1) }, { side "_pinky2", side "_pinky1", S(PINKY2) }, { side "_pinky3", side "_pinky2", S(PINKY3) }, \
    { side "_ring1", side "_wrist", S(RING1) }, { side "_ring2", side "_ring1", S(RING2) }, { side "_ring3", side "_ring2", S(RING3) }, \
    { side "_thumb1", side "_wrist", S(THUMB1) }, { side "_thumb2", side "_thumb1", S(THUMB2) }, { side "_thumb3", side "_thumb2", S(THUMB3) }
static const Row SMPLX[] = {
    { "pelvis", NULL, CR_HIPS },
    { "left_hip", "pelvis", L(THIGH) },
    { "right_hip", "pelvis", R(THIGH) },
    { "spine1", "pelvis", CR_SPINE1 },
    { "left_knee", "left_hip", L(SHIN) },
    { "right_knee", "right_hip", R(SHIN) },
    { "spine2", "spine1", CR_SPINE2 },
    { "left_ankle", "left_knee", L(FOOT) },
    { "right_ankle", "right_knee", R(FOOT) },
    { "spine3", "spine2", CR_CHEST },
    { "left_foot", "left_ankle", L(TOE) },
    { "right_foot", "right_ankle", R(TOE) },
    { "neck", "spine3", CR_NECK1 },
    { "left_collar", "spine3", L(CLAVICLE) },
    { "right_collar", "spine3", R(CLAVICLE) },
    { "head", "neck", CR_HEAD },
    { "left_shoulder", "left_collar", L(UPPER_ARM) },
    { "right_shoulder", "right_collar", R(UPPER_ARM) },
    { "left_elbow", "left_shoulder", L(FOREARM) },
    { "right_elbow", "right_shoulder", R(FOREARM) },
    { "left_wrist", "left_elbow", L(HAND) },
    { "right_wrist", "right_elbow", R(HAND) },
    { "jaw", "head", CR_JAW },
    { "left_eye_smplhf", "head", CR_EYE_L },
    { "right_eye_smplhf", "head", CR_EYE_R },
    SMPLX_HAND("left", L),
    SMPLX_HAND("right", R),
};

// Mixamo (65 joints; the files put "mixamorig:" before every name, which the match ignores). "LeftLeg" is the shin.
#define MIXAMO_FINGER(side, f, S, r1, r2, r3)                                                                                                  \
    { side "Hand" f "1", side "Hand", S(r1) }, { side "Hand" f "2", side "Hand" f "1", S(r2) }, { side "Hand" f "3", side "Hand" f "2", S(r3) }, \
    { side "Hand" f "4", side "Hand" f "3", O }
#define MIXAMO_SIDE(side, S)                                                                                                  \
    { side "Shoulder", "Spine2", S(CLAVICLE) }, { side "Arm", side "Shoulder", S(UPPER_ARM) }, { side "ForeArm", side "Arm", S(FOREARM) }, \
    { side "Hand", side "ForeArm", S(HAND) },                                                                                 \
    MIXAMO_FINGER(side, "Thumb", S, THUMB1, THUMB2, THUMB3), MIXAMO_FINGER(side, "Index", S, INDEX1, INDEX2, INDEX3),          \
    MIXAMO_FINGER(side, "Middle", S, MIDDLE1, MIDDLE2, MIDDLE3), MIXAMO_FINGER(side, "Ring", S, RING1, RING2, RING3),          \
    MIXAMO_FINGER(side, "Pinky", S, PINKY1, PINKY2, PINKY3),                                                                   \
    { side "UpLeg", "Hips", S(THIGH) }, { side "Leg", side "UpLeg", S(SHIN) }, { side "Foot", side "Leg", S(FOOT) },             \
    { side "ToeBase", side "Foot", S(TOE) }, { side "Toe_End", side "ToeBase", O }
static const Row MIXAMO[] = {
    { "Hips", NULL, CR_HIPS },
    { "Spine", "Hips", CR_SPINE1 },
    { "Spine1", "Spine", CR_SPINE2 },
    { "Spine2", "Spine1", CR_CHEST },
    { "Neck", "Spine2", CR_NECK1 },
    { "Head", "Neck", CR_HEAD },
    { "HeadTop_End", "Head", O },
    MIXAMO_SIDE("Left", L),
    MIXAMO_SIDE("Right", R),
};

// The Unreal Engine 5 mannequin (Manny and Quinn): five spine bones, two neck bones, metacarpals, two twist bones per
// limb segment (the first takes the twist role) and the IK helper bones under the root.
#define UE5_FINGER(f, s, S, r1, r2, r3)                                                                                                       \
    { f "_metacarpal_" s, "hand_" s, O }, { f "_01_" s, f "_metacarpal_" s, S(r1) }, { f "_02_" s, f "_01_" s, S(r2) }, { f "_03_" s, f "_02_" s, S(r3) }
#define UE5_SIDE(s, S)                                                                                                         \
    { "clavicle_" s, "spine_05", S(CLAVICLE) }, { "upperarm_" s, "clavicle_" s, S(UPPER_ARM) }, { "lowerarm_" s, "upperarm_" s, S(FOREARM) }, \
    { "hand_" s, "lowerarm_" s, S(HAND) },                                                                                     \
    UE5_FINGER("index", s, S, INDEX1, INDEX2, INDEX3), UE5_FINGER("middle", s, S, MIDDLE1, MIDDLE2, MIDDLE3),                   \
    UE5_FINGER("ring", s, S, RING1, RING2, RING3), UE5_FINGER("pinky", s, S, PINKY1, PINKY2, PINKY3),                           \
    { "thumb_01_" s, "hand_" s, S(THUMB1) }, { "thumb_02_" s, "thumb_01_" s, S(THUMB2) }, { "thumb_03_" s, "thumb_02_" s, S(THUMB3) }, \
    { "lowerarm_twist_01_" s, "lowerarm_" s, S(FOREARM_TWIST) }, { "lowerarm_twist_02_" s, "lowerarm_" s, O },                  \
    { "upperarm_twist_01_" s, "upperarm_" s, S(UPPER_ARM_TWIST) }, { "upperarm_twist_02_" s, "upperarm_" s, O },                \
    { "thigh_" s, "pelvis", S(THIGH) }, { "calf_" s, "thigh_" s, S(SHIN) }, { "foot_" s, "calf_" s, S(FOOT) }, { "ball_" s, "foot_" s, S(TOE) }, \
    { "calf_twist_01_" s, "calf_" s, S(SHIN_TWIST) }, { "calf_twist_02_" s, "calf_" s, O },                                     \
    { "thigh_twist_01_" s, "thigh_" s, S(THIGH_TWIST) }, { "thigh_twist_02_" s, "thigh_" s, O }
static const Row UE5[] = {
    { "root", NULL, CR_ROOT },
    { "pelvis", "root", CR_HIPS },
    { "spine_01", "pelvis", CR_SPINE1 },
    { "spine_02", "spine_01", CR_SPINE2 },
    { "spine_03", "spine_02", CR_SPINE3 },
    { "spine_04", "spine_03", CR_SPINE4 },
    { "spine_05", "spine_04", CR_CHEST },
    { "neck_01", "spine_05", CR_NECK1 },
    { "neck_02", "neck_01", CR_NECK2 },
    { "head", "neck_02", CR_HEAD },
    UE5_SIDE("l", L),
    UE5_SIDE("r", R),
    { "ik_foot_root", "root", O },
    { "ik_foot_l", "ik_foot_root", O },
    { "ik_foot_r", "ik_foot_root", O },
    { "ik_hand_root", "root", O },
    { "ik_hand_gun", "ik_hand_root", O },
    { "ik_hand_l", "ik_hand_gun", O },
    { "ik_hand_r", "ik_hand_gun", O },
};

// The CMU motion capture library as BVH (31 joints): hip joints between the hips and the legs, LowerBack as the first
// spine bone, one finger and the thumb per hand.
#define CMU_SIDE(s, side, S)                                                                                                     \
    { s "HipJoint", "Hips", O }, { side "UpLeg", s "HipJoint", S(THIGH) }, { side "Leg", side "UpLeg", S(SHIN) }, { side "Foot", side "Leg", S(FOOT) }, \
    { side "ToeBase", side "Foot", S(TOE) }
#define CMU_ARM(s, side, S)                                                                                                     \
    { side "Shoulder", "Spine1", S(CLAVICLE) }, { side "Arm", side "Shoulder", S(UPPER_ARM) }, { side "ForeArm", side "Arm", S(FOREARM) }, \
    { side "Hand", side "ForeArm", S(HAND) }, { side "FingerBase", side "Hand", O }, { side "HandIndex1", side "FingerBase", S(INDEX1) }, \
    { s "Thumb", side "Hand", S(THUMB1) }
static const Row CMU[] = {
    { "Hips", NULL, CR_HIPS },
    CMU_SIDE("L", "Left", L),
    CMU_SIDE("R", "Right", R),
    { "LowerBack", "Hips", CR_SPINE1 },
    { "Spine", "LowerBack", CR_SPINE2 },
    { "Spine1", "Spine", CR_CHEST },
    { "Neck", "Spine1", CR_NECK1 },
    { "Neck1", "Neck", CR_NECK2 },
    { "Head", "Neck1", CR_HEAD },
    CMU_ARM("L", "Left", L),
    CMU_ARM("R", "Right", R),
};

// The RGB MoCap's Humanoid52 (its mocap/mixamo_rig.py, the FBX of mocap/fbx_writer.py): Mixamo's names without the
// "mixamorig:" prefix, three bones per finger and no end joints (the file's "<bone>_end" tips are not bones of it).
// "LeftLeg" is the shin, as in Mixamo.
#define RGB_FINGER(side, f, S, r1, r2, r3) \
    { side "Hand" f "1", side "Hand", S(r1) }, { side "Hand" f "2", side "Hand" f "1", S(r2) }, { side "Hand" f "3", side "Hand" f "2", S(r3) }
static const Row RGBMOCAP52[] = {
    { "Hips", NULL, CR_HIPS },
    { "LeftUpLeg", "Hips", L(THIGH) },
    { "RightUpLeg", "Hips", R(THIGH) },
    { "Spine", "Hips", CR_SPINE1 },
    { "LeftLeg", "LeftUpLeg", L(SHIN) },
    { "RightLeg", "RightUpLeg", R(SHIN) },
    { "Spine1", "Spine", CR_SPINE2 },
    { "LeftFoot", "LeftLeg", L(FOOT) },
    { "RightFoot", "RightLeg", R(FOOT) },
    { "Spine2", "Spine1", CR_CHEST },
    { "LeftToeBase", "LeftFoot", L(TOE) },
    { "RightToeBase", "RightFoot", R(TOE) },
    { "Neck", "Spine2", CR_NECK1 },
    { "LeftShoulder", "Spine2", L(CLAVICLE) },
    { "RightShoulder", "Spine2", R(CLAVICLE) },
    { "Head", "Neck", CR_HEAD },
    { "LeftArm", "LeftShoulder", L(UPPER_ARM) },
    { "RightArm", "RightShoulder", R(UPPER_ARM) },
    { "LeftForeArm", "LeftArm", L(FOREARM) },
    { "RightForeArm", "RightArm", R(FOREARM) },
    { "LeftHand", "LeftForeArm", L(HAND) },
    { "RightHand", "RightForeArm", R(HAND) },
    RGB_FINGER("Left", "Thumb", L, THUMB1, THUMB2, THUMB3),
    RGB_FINGER("Left", "Index", L, INDEX1, INDEX2, INDEX3),
    RGB_FINGER("Left", "Middle", L, MIDDLE1, MIDDLE2, MIDDLE3),
    RGB_FINGER("Left", "Ring", L, RING1, RING2, RING3),
    RGB_FINGER("Left", "Pinky", L, PINKY1, PINKY2, PINKY3),
    RGB_FINGER("Right", "Thumb", R, THUMB1, THUMB2, THUMB3),
    RGB_FINGER("Right", "Index", R, INDEX1, INDEX2, INDEX3),
    RGB_FINGER("Right", "Middle", R, MIDDLE1, MIDDLE2, MIDDLE3),
    RGB_FINGER("Right", "Ring", R, RING1, RING2, RING3),
    RGB_FINGER("Right", "Pinky", R, PINKY1, PINKY2, PINKY3),
};

// SOMA Native77, the skeleton GEM-X animates (the RGB MoCap exports it as is): SOMA30's names plus the head's tip, a
// metacarpal before each finger but the thumb ("LeftHandIndex1"; the phalanges are 2..4, as the RGB MoCap's
// gemx_retarget.py maps them), a tip after each finger and the toes' tips. "LeftLeg" is the thigh, as in SOMA30.
#define SOMA_FINGER(h, f, S, r1, r2, r3)                                                                                             \
    { h f "1", h, O }, { h f "2", h f "1", S(r1) }, { h f "3", h f "2", S(r2) }, { h f "4", h f "3", S(r3) }, { h f "End", h f "4", O }
#define SOMA_ARM(side, S)                                                                                                             \
    { side "Shoulder", "Chest", S(CLAVICLE) }, { side "Arm", side "Shoulder", S(UPPER_ARM) }, { side "ForeArm", side "Arm", S(FOREARM) }, \
    { side "Hand", side "ForeArm", S(HAND) }, { side "HandThumb1", side "Hand", S(THUMB1) },                                        \
    { side "HandThumb2", side "HandThumb1", S(THUMB2) }, { side "HandThumb3", side "HandThumb2", S(THUMB3) },                         \
    { side "HandThumbEnd", side "HandThumb3", O }, SOMA_FINGER(side "Hand", "Index", S, INDEX1, INDEX2, INDEX3),                    \
    SOMA_FINGER(side "Hand", "Middle", S, MIDDLE1, MIDDLE2, MIDDLE3), SOMA_FINGER(side "Hand", "Ring", S, RING1, RING2, RING3),       \
    SOMA_FINGER(side "Hand", "Pinky", S, PINKY1, PINKY2, PINKY3)
#define SOMA_LEG(side, S)                                                                                                             \
    { side "Leg", "Hips", S(THIGH) }, { side "Shin", side "Leg", S(SHIN) }, { side "Foot", side "Shin", S(FOOT) },                     \
    { side "ToeBase", side "Foot", S(TOE) }, { side "ToeEnd", side "ToeBase", O }
static const Row SOMA77[] = {
    { "Hips", NULL, CR_HIPS },
    { "Spine1", "Hips", CR_SPINE1 },
    { "Spine2", "Spine1", CR_SPINE2 },
    { "Chest", "Spine2", CR_CHEST },
    { "Neck1", "Chest", CR_NECK1 },
    { "Neck2", "Neck1", CR_NECK2 },
    { "Head", "Neck2", CR_HEAD },
    { "HeadEnd", "Head", O },
    { "Jaw", "Head", CR_JAW },
    { "LeftEye", "Head", CR_EYE_L },
    { "RightEye", "Head", CR_EYE_R },
    SOMA_ARM("Left", L),
    SOMA_ARM("Right", R),
    SOMA_LEG("Left", L),
    SOMA_LEG("Right", R),
};

#undef L
#undef R
#undef O

#define SKL_MAX_JOINTS 96
typedef struct Lib {
    const char* code;
    const char* name; // msgid
    const char* note; // msgid
    const Row* rows;
    int count;
    SkelLibJoint joints[SKL_MAX_JOINTS];
    bool ready;
} Lib;

#define ROWS(x) x, (int)(sizeof x / sizeof x[0])
static Lib LIBS[SKL_COUNT] = {
    { "soma30", N_("Kimodo SOMA (30 juntas)"), N_("O esqueleto compacto que o gerador de movimento Kimodo usa."), ROWS(SOMA30), { { 0 } }, false },
    { "smpl", N_("SMPL (24 juntas)"), N_("Só para ler arquivos que você já tem: o SMPL tem licença de pesquisa e o Tlender não traz nenhum arquivo dele."),
      ROWS(SMPL), { { 0 } }, false },
    { "smplx", N_("SMPL-X (55 juntas)"),
      N_("Só para ler arquivos que você já tem: o SMPL-X tem licença de pesquisa e o Tlender não traz nenhum arquivo dele."), ROWS(SMPLX), { { 0 } }, false },
    { "mixamo", N_("Mixamo (65 juntas)"), N_("O esqueleto dos personagens e clipes do Mixamo."), ROWS(MIXAMO), { { 0 } }, false },
    { "ue5", N_("Manequim da Unreal Engine 5"), N_("O esqueleto do Manny e da Quinn, com os ossos de torção e de IK."), ROWS(UE5), { { 0 } }, false },
    { "cmu", N_("BVH do CMU (31 juntas)"), N_("O esqueleto dos arquivos BVH da biblioteca de captura de movimento da Carnegie Mellon."), ROWS(CMU), { { 0 } },
      false },
    { "rgbmocap52", N_("RGB MoCap Humanoid52 (52 juntas)"),
      N_("O esqueleto do FBX que o RGB MoCap exporta (ExMR, FlowHMR, GVHMR): os nomes do Mixamo sem prefixo e três ossos por dedo."),
      ROWS(RGBMOCAP52), { { 0 } }, false },
    { "soma77", N_("SOMA Native77 do GEM-X (77 juntas)"),
      N_("O esqueleto que o GEM-X anima e o RGB MoCap exporta: o SOMA com metacarpos, pontas dos dedos, mandíbula e olhos."), ROWS(SOMA77),
      { { 0 } }, false },
};

static Lib* lib(int id) {
    if (id < 0 || id >= SKL_COUNT) return NULL;
    Lib* l = &LIBS[id];
    if (!l->ready) {
        if (l->count > SKL_MAX_JOINTS) l->count = SKL_MAX_JOINTS;
        for (int i = 0; i < l->count; i++) {
            l->joints[i].name = l->rows[i].name;
            l->joints[i].role = l->rows[i].role;
            l->joints[i].parent = -1;
            for (int k = 0; l->rows[i].parent && k < i; k++)
                if (strcmp(l->rows[k].name, l->rows[i].parent) == 0) l->joints[i].parent = k;
        }
        l->ready = true;
    }
    return l;
}

const char* skellib_code(int id) { return lib(id) ? LIBS[id].code : ""; }
const char* skellib_name(int id) { return lib(id) ? LIBS[id].name : ""; }
const char* skellib_note(int id) { return lib(id) ? LIBS[id].note : ""; }
int skellib_joint_count(int id) { return lib(id) ? LIBS[id].count : 0; }
const SkelLibJoint* skellib_joints(int id) { return lib(id) ? LIBS[id].joints : NULL; }
int skellib_from_code(const char* code) {
    for (int i = 0; code && i < SKL_COUNT; i++)
        if (strcmp(LIBS[i].code, code) == 0) return i;
    return -1;
}

// A bone's name without a "namespace:" in front.
static const char* bare(const char* name) {
    const char* colon = strrchr(name, ':');
    return colon ? colon + 1 : name;
}

static bool same_name(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

static int find_joint_bone(const Armature* a, const char* joint) {
    for (int b = 0; b < a->bone_count; b++)
        if (same_name(bare(a->bones[b].name), joint)) return b;
    return -1;
}

int skellib_match(int id, const Armature* a, int* roles_found, int* roles_total, int* bones_matched) {
    Lib* l = lib(id);
    int found = 0, rf = 0, rt = 0, bm = 0;
    if (l && a) {
        for (int i = 0; i < l->count; i++) {
            bool has = find_joint_bone(a, l->joints[i].name) >= 0;
            found += has;
            if (l->joints[i].role != CR_NONE) rt++, rf += has;
        }
        for (int b = 0; b < a->bone_count; b++) {
            const char* n = bare(a->bones[b].name);
            for (int i = 0; i < l->count; i++)
                if (same_name(n, l->joints[i].name)) {
                    bm++;
                    break;
                }
        }
    }
    if (roles_found) *roles_found = rf;
    if (roles_total) *roles_total = rt;
    if (bones_matched) *bones_matched = bm;
    return found;
}

int skellib_detect(const Armature* a) {
    int best = -1, best_score = 0;
    if (!a || a->bone_count <= 0) return -1;
    for (int id = 0; id < SKL_COUNT; id++) {
        int rf, rt, bm, found = skellib_match(id, a, &rf, &rt, &bm);
        if (rf < rt) continue;                      // a joint with a role is missing: another skeleton
        if (bm * 10 < a->bone_count * 6) continue;  // most of the armature is something else
        // a tie (Humanoid52 is Mixamo's 65 without the ends) goes to the one with fewer of its joints missing
        int score = (found * 1000 + bm) * 100 - (skellib_joint_count(id) - found);
        if (score > best_score) best_score = score, best = id;
    }
    return best;
}

int skellib_map(int id, const Armature* a, CharMap* out) {
    Lib* l = lib(id);
    if (!out) return 0;
    charmap_clear(out);
    if (!l || !a) return 0;
    int n = 0;
    for (int i = 0; i < l->count; i++) {
        if (l->joints[i].role == CR_NONE) continue;
        int b = find_joint_bone(a, l->joints[i].name);
        if (b < 0) continue;
        charmap_set_role(out, l->joints[i].role, a->bones[b].name, "", 1.0f, CSRC_NAMES);
        n++;
    }
    if (!n) return 0;
    out->source = CSRC_NAMES;
    snprintf(out->convention, sizeof out->convention, "%s", l->code);
    charpose_update(a, out);
    charmap_classify(a, out, NULL);
    return n;
}

// --- Building a skeleton -------------------------------------------------------------------------------------------------------

// Where a role's joint is in a person 1.7 m tall in the T pose (the left side; the right is mirrored in X), and where
// its bone ends. The spine and the neck are placed by how many of their bones the skeleton has.
static bool canon(int role, int spine_at, int spine_n, int neck_at, int neck_n, vec3* head, vec3* tail) {
    float mx = charrole_side(role) == 2 ? -1.0f : 1.0f;
    int left = charrole_side(role) == 2 ? charrole_mirror(role) : role;
    vec3 h = v3(0, 0, 0), t = v3(0, 0, 0.1f);
    switch (left) {
    case CR_ROOT: h = v3(0, 0, 0), t = v3(0, 0.1f, 0); break;
    case CR_HIPS: h = v3(0, 0, 1.0f), t = v3(0, 0, 1.1f); break;
    case CR_HEAD: h = v3(0, 0, 1.5f), t = v3(0, 0, 1.7f); break;
    case CR_JAW: h = v3(0, -0.02f, 1.55f), t = v3(0, -0.1f, 1.5f); break;
    case CR_EYE_L: h = v3(0.03f, -0.08f, 1.62f), t = v3(0.03f, -0.12f, 1.62f); break;
    case CR_CLAVICLE_L: h = v3(0.02f, 0, 1.36f), t = v3(0.15f, 0, 1.38f); break;
    case CR_UPPER_ARM_L: h = v3(0.15f, 0, 1.38f), t = v3(0.43f, 0, 1.38f); break;
    case CR_FOREARM_L: h = v3(0.43f, 0, 1.38f), t = v3(0.68f, 0, 1.38f); break;
    case CR_HAND_L: h = v3(0.68f, 0, 1.38f), t = v3(0.76f, 0, 1.38f); break;
    case CR_THIGH_L: h = v3(0.1f, 0, 1.0f), t = v3(0.1f, -0.02f, 0.55f); break;
    case CR_SHIN_L: h = v3(0.1f, -0.02f, 0.55f), t = v3(0.1f, 0, 0.1f); break;
    case CR_FOOT_L: h = v3(0.1f, 0, 0.1f), t = v3(0.1f, -0.12f, 0.02f); break;
    case CR_TOE_L: h = v3(0.1f, -0.12f, 0.02f), t = v3(0.1f, -0.2f, 0.02f); break;
    case CR_UPPER_ARM_TWIST_L: h = v3(0.29f, 0, 1.38f), t = v3(0.43f, 0, 1.38f); break;
    case CR_FOREARM_TWIST_L: h = v3(0.555f, 0, 1.38f), t = v3(0.68f, 0, 1.38f); break;
    case CR_THIGH_TWIST_L: h = v3(0.1f, -0.01f, 0.775f), t = v3(0.1f, -0.02f, 0.55f); break;
    case CR_SHIN_TWIST_L: h = v3(0.1f, -0.01f, 0.325f), t = v3(0.1f, 0, 0.1f); break;
    default:
        if (role >= CR_SPINE1 && role <= CR_CHEST) {
            int n = spine_n > 0 ? spine_n : 1;
            h = v3(0, 0, 1.1f + 0.3f * (float)spine_at / (float)n), t = v3(0, 0, 1.1f + 0.3f * (float)(spine_at + 1) / (float)n);
        } else if (role == CR_NECK1 || role == CR_NECK2) {
            int n = neck_n > 0 ? neck_n : 1;
            h = v3(0, 0, 1.4f + 0.1f * (float)neck_at / (float)n), t = v3(0, 0, 1.4f + 0.1f * (float)(neck_at + 1) / (float)n);
        } else if (charrole_is_finger(left)) {
            int f = (left - CR_THUMB1_L) / 3, k = (left - CR_THUMB1_L) % 3;
            float y = f == 0 ? -0.04f : -0.03f + 0.02f * (float)f, x0 = (f == 0 ? 0.70f : 0.76f) + 0.03f * (float)k;
            h = v3(x0, y, 1.38f), t = v3(x0 + 0.03f, y, 1.38f);
        } else return false;
        break;
    }
    *head = v3(h.x * mx, h.y, h.z);
    *tail = v3(t.x * mx, t.y, t.z);
    return true;
}

bool skellib_build(int id, Armature* out, float height) {
    Lib* l = lib(id);
    if (!l || !out) return false;
    float k = (height > 0.0f ? height : 1.7f) / 1.7f;
    out->bone_count = 0;
    out->revision++;
    int n = l->count, spine_n = 0, neck_n = 0;
    static vec3 head[SKL_MAX_JOINTS], tail[SKL_MAX_JOINTS];
    static bool placed[SKL_MAX_JOINTS];
    for (int i = 0; i < n; i++) {
        int r = l->joints[i].role;
        spine_n += r >= CR_SPINE1 && r <= CR_CHEST;
        neck_n += r == CR_NECK1 || r == CR_NECK2;
    }
    int spine_at = 0, neck_at = 0;
    for (int i = 0; i < n; i++) {
        int r = l->joints[i].role;
        placed[i] = r != CR_NONE && canon(r, spine_at, spine_n, neck_at, neck_n, &head[i], &tail[i]);
        if (r >= CR_SPINE1 && r <= CR_CHEST) spine_at++;
        if (r == CR_NECK1 || r == CR_NECK2) neck_at++;
    }
    // a joint without a role: halfway to its first child that has a place, else at the end of its parent's bone
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n; i++) {
            if (placed[i]) continue;
            int p = l->joints[i].parent, child = -1;
            for (int c = i + 1; c < n && child < 0; c++)
                if (l->joints[c].parent == i && placed[c]) child = c;
            if (p >= 0 && !placed[p]) continue;
            vec3 from = p >= 0 ? head[p] : v3(0, 0, 0), end = p >= 0 ? tail[p] : v3(0, 0, 0.1f);
            if (child >= 0) {
                head[i] = v3_add(from, v3_scale(v3_sub(head[child], from), 0.5f));
                tail[i] = head[child];
            } else {
                head[i] = end;
                vec3 d = v3_sub(end, from);
                float len = v3_len(d);
                tail[i] = v3_add(end, len > 1e-6f ? v3_scale(d, 0.3f) : v3(0, 0, 0.05f));
            }
            placed[i] = true;
        }
    for (int i = 0; i < n; i++) {
        if (!placed[i]) head[i] = v3(0, 0, 0), tail[i] = v3(0, 0, 0.05f);
        if (v3_len(v3_sub(tail[i], head[i])) < 1e-4f) tail[i] = v3_add(head[i], v3(0, 0, 0.03f));
        int b = armature_add_bone(out, l->joints[i].name, v3_scale(head[i], k), v3_scale(tail[i], k));
        if (b < 0) return false;
        if (l->joints[i].parent >= 0) armature_set_bone_parent(out, b, l->joints[i].parent, false);
    }
    out->active = 0;
    armature_update(out);
    return true;
}

// --- The test motion ---------------------------------------------------------------------------------------------------------------

static void turn(Armature* a, const CharMap* m, int role, vec3 axis, float deg) {
    int b = charmap_bone(a, m, role);
    if (b < 0) return;
    armature_update(a);
    float cur[4], t[4], want[4];
    charpose_bone_rotation(&a->bones[b], false, cur);
    quat_from_axis_angle(axis, deg * 3.14159265f / 180.0f, t);
    quat_mul(t, cur, want);
    charpose_set_role_rotation(a, m, role, want);
}

void skellib_test_pose(Armature* a, const CharMap* m, float phase) {
    if (!a || !m) return;
    float ph = 2.0f * 3.14159265f * phase, s = sinf(ph), c = cosf(ph);
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].loc = v3(0, 0, 0);
        quat_identity(a->bones[b].quat);
    }
    armature_update(a);
    charpose_apply(a, m, 0.0f);
    int hips = charmap_control(a, m, CR_HIPS), hb = charmap_bone(a, m, CR_HIPS);
    if (hips < 0 || hb < 0) return;
    // the size of the steps: the height of the hips
    float size = a->bones[hb].head.z > 1e-6f ? a->bones[hb].head.z : 1.0f;
    armature_update(a);
    armature_set_pose_matrix(a, hips, mat4_mul(mat4_translate(v3(0.02f * s * size, 0, (0.02f + 0.015f * cosf(2.0f * ph)) * size)), a->bones[hips].pose));
    vec3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);
    turn(a, m, CR_HIPS, Z, 6.0f * s);
    turn(a, m, CR_SPINE1, Z, -4.0f * s);
    turn(a, m, CR_CHEST, Z, -6.0f * s);
    turn(a, m, CR_HEAD, Z, 8.0f * s);
    for (int side = 0; side < 2; side++) {
        int d = side ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        float sg = side ? -1.0f : 1.0f, ss = side ? -s : s, cc = side ? -c : c;
        turn(a, m, CR_THIGH_L + d, X, -26.0f * ss);
        turn(a, m, CR_SHIN_L + d, X, 28.0f + 24.0f * cc);
        turn(a, m, CR_FOOT_L + d, X, -8.0f * ss);
        turn(a, m, CR_UPPER_ARM_L + d, Y, sg * 72.0f);
        turn(a, m, CR_UPPER_ARM_L + d, X, 22.0f * ss);
        turn(a, m, CR_FOREARM_L + d, X, -(18.0f + 12.0f * ss));
    }
    armature_update(a);
}

// Modular auto-rig (Rigify's meta-rig, mGear's guides, Advanced Skeleton's fit skeleton): a meta-rig armature whose
// bones carry modules (spine, neck, arm, leg, finger, chain, basic, aim) is turned into a separate rig armature by
// Generate, built only from the rig primitives (constraints, drivers, custom properties, Spline IK, B-Bones,
// Symmetrize, mesh picking). Then the animator's tools: IK/FK with snapping both ways, space switching that keeps the
// visual place, curls, foot roll, and the picker laid out from the rig.
//
// The generated rig has three layers of bones named by prefix: controls (no prefix: "hand_ik.L", "upper_arm_fk.L"),
// DEF- (the deforming bones: they blend the IK and FK chains and are where child modules attach, the role Rigify
// gives its ORG- bones, so a meta bone costs one bone less) and MCH- (mechanism; each has a reason, see autorig.c).
// Right-side modules are made from the left ones by Symmetrize. Generate again (regenerate) keeps
// the rig object, so meshes stay bound (modifier, parents), vertex groups of DEF bones keep their weights, the
// controls' actions keep their curves (by name), the pose and the property values stay; the bones are replaced only
// when something changed.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"

typedef struct Scene Scene;

// --- Modules -----------------------------------------------------------------------------------------------------------
// A module covers the bone that has it and its chain: the connected children one after the other (for a leg, the heel
// marker bone too). Bones no module covers become basic modules.
typedef enum RigModuleType {
    RMOD_NONE = 0,
    RMOD_SPINE,   // spine: Spline IK through the hips / torso / chest controls, FK controls, B-Bones
    RMOD_NECK,    // neck and head: FK, the head's rotation can follow the neck or stay (isolate)
    RMOD_ARM,     // arm: IK/FK, pole, stretchy IK with a limit, B-Bone twist or twist bones, space switch
    RMOD_LEG,     // leg: the arm's plus foot roll (heel, tip, ball pivots)
    RMOD_FINGER,  // finger: FK with a curl property, optional IK
    RMOD_CHAIN,   // tail / tentacle: FK, optional Spline IK
    RMOD_BASIC,   // a control and its DEF bone
    RMOD_AIM,     // eye / aim: looks at a target under a shared one ("eyes")
    // The face (autorig_face.inc)
    RMOD_JAW,     // jaw: hinge to chin, the control and its DEF bone
    RMOD_LIPS,    // on the mouth marker: the lip.T / lip.B chains of both sides (center to corner), corners, Sticky, Zip
    RMOD_EYELID,  // the upper lid chain (inner to outer corner; the lower one is named .B): Blink about the eye (the target)
    RMOD_BROW,    // brow chain: a master and tweaks
    RMOD_CHEEK,   // cheek: a master (following the lip corner) and tweaks
    RMOD_NOSE,    // nose: bridge to tip, the master at the tip
    RMOD_TONGUE,  // tongue: FK with a curl property, as a finger
    RMOD_COUNT
} RigModuleType;

typedef enum RigTwist { RTWIST_NONE = 0, RTWIST_BBONE, RTWIST_BONES, RTWIST_COUNT } RigTwist;

enum RigModuleFlags {
    RMF_STRETCH = 1 << 0,   // arm, leg: stretchy IK (up to stretch_max) with a "stretch" property
    RMF_FOOT_ROLL = 1 << 1, // leg: heel / tip / ball pivots driven by "roll" and friends
    RMF_ISOLATE = 1 << 2,   // neck: the head's "isolate" property (rotation follows the root instead of the neck)
    RMF_IK = 1 << 3,        // finger: an IK chain too, with its IK/FK property
    RMF_SPLINE = 1 << 4,    // chain: Spline IK through three controls, with its IK/FK property
    RMF_FK = 1 << 5,        // spine: FK controls, with the spine's IK/FK property
    RMF_DEFORM = 1 << 6,    // basic, aim: the module has a DEF bone
    RMF_BBONES = 1 << 7,    // spine, neck, chain, finger: the DEF bones are B-Bones (segments)
    RMF_STICKY = 1 << 8,    // lips: the Sticky and Zip properties (the lips seal)
    RMF_FOLLOW = 1 << 9,    // cheek: the master follows the lip corner of its side
};

void rig_module_defaults(RigModule* m, int type);
const char* rig_module_type_name(int type); // msgid
const char* rig_twist_name(int twist);      // msgid
// The bones a module covers, from its first bone: the chain of single connected children (spine, limbs, fingers,
// chains), at most cap. Returns how many.
int autorig_module_chain(const Armature* meta, int bone, int* out, int cap);
// The chain length a module type needs (min), and the most it uses (0: any).
int rig_module_min_bones(int type);
int rig_module_max_bones(int type);
// The bones a face module covers beside its own chain: the lower lid of an eyelid module, the four lip chains of the
// lips (children of the mouth bone named lip.T.L, lip.T.R, lip.B.L, lip.B.R, center to corner). Returns how many.
int autorig_module_extra(const Armature* meta, int bone, int* out, int cap);

// --- Validation (the viewport shows these in Edit Mode) ------------------------------------------------------------
typedef enum AutorigIssueLevel { AUTORIG_ISSUE_WARNING = 0, AUTORIG_ISSUE_ERROR } AutorigIssueLevel;
typedef struct AutorigIssue {
    int bone;            // where it is shown
    int level;           // AutorigIssueLevel
    char text[160];      // translated
} AutorigIssue;
// Modules with too short chains, rolls that don't follow the bend, straight elbows / knees with no pole to deduce,
// overlapping modules. Returns how many (at most cap are written).
int autorig_validate(const Armature* meta, AutorigIssue* out, int cap);
// The bend axis of a limb chain (the normal of head, joint and tip), false when the chain is straight.
bool autorig_bend_axis(vec3 a, vec3 b, vec3 c, vec3* axis);
// Recalculate Roll of a module's chain: each bone's X axis on the bend axis (what IK chains need). Returns how many.
int autorig_fix_roll(Armature* meta, int bone);

// --- Meta-rigs (Add > Armature) -------------------------------------------------------------------------------------
typedef enum MetaRigPreset {
    METARIG_HUMAN = 0, METARIG_HUMAN_SIMPLE, METARIG_QUADRUPED, METARIG_ARM, METARIG_LEG, METARIG_SPINE, METARIG_TAIL,
    METARIG_BASIC, METARIG_FACE, METARIG_HUMAN_FACE, METARIG_COUNT
} MetaRigPreset;
const char* metarig_preset_name(int preset); // msgid
void metarig_build(Armature* a, int preset); // into an empty armature
int scene_add_metarig(Scene* s, int preset, vec3 at); // the new object, -1

// --- Generate -----------------------------------------------------------------------------------------------------------
typedef struct AutoRigReport {
    int bones, ctrl, def, mch;
    int modules, props, drivers;
    int warnings;
    bool created;        // a new rig object (else regenerated)
    bool unchanged;      // regenerated with the same bones: nothing replaced
    double ms;
    char error[160];
} AutoRigReport;
// Generates (or regenerates) the rig of a meta-rig object: Armature.autorig_target names it ("" or missing: a new
// object "<meta>.rig", next to the meta-rig). Returns the rig object, -1 with rep->error set.
int autorig_generate(Scene* s, int meta_object, AutoRigReport* rep);

// --- The generated rig: modules and the animator's tools -------------------------------------------------------------
// Bone tags of a generated rig (Bone.rig_role / rig_kind).
typedef enum RigRole { RROLE_NONE = 0, RROLE_CTRL, RROLE_DEF, RROLE_MCH } RigRole;
typedef enum RigKind {
    RK_NONE = 0, RK_ROOT, RK_FK, RK_IK, RK_IK_CTRL, RK_POLE, RK_DEF, RK_SOCKET, RK_SPACE, RK_ROLL, RK_TOE_IK,
    RK_MASTER, RK_TWEAK, RK_CURL, RK_SPLINE, RK_AIM, RK_AIM_TARGET, RK_BASIC, RK_TWIST,
    RK_JAW, RK_FACE_MASTER, RK_FACE_TWEAK, RK_FACE_POINT, // the face: the jaw, main controls, tweaks, MCH points
    RK_COUNT
} RigKind;

#define TL_RIG_CHAIN 12
typedef struct RigModuleInfo {
    int id;              // Bone.rig_module
    int type;            // RigModuleType
    int side;            // 0 center, 1 left (.L), 2 right (.R)
    char name[64];       // "Arm.L" (translated type + side)
    int count;           // bones in the chain
    int fk[TL_RIG_CHAIN], ik[TL_RIG_CHAIN], def[TL_RIG_CHAIN]; // by index (-1)
    int ik_ctrl, pole;   // -1
    int holder;          // the control with the module's properties, -1
    int collections;     // bits of the collections its controls are in
} RigModuleInfo;
// The modules of a generated rig, in id order. Returns how many (at most cap).
int autorig_modules(const Armature* rig, RigModuleInfo* out, int cap);
// The module a bone belongs to, -1.
int autorig_bone_module(const Armature* rig, int bone);

// Snap: to_fk true gives the FK controls the IK chain's pose (then switching to FK keeps the pose); false gives the IK
// control and the pole the FK chain's pose (foot roll properties back to 0). switch_mode also sets the IK/FK property
// to that mode. The scene is evaluated.
bool autorig_snap(Scene* s, int rig_object, int module, bool to_fk, bool switch_mode);
// Snap + key: at the frame (start == end) or on every frame of a range: snap, switch and key the controls that moved
// and the IK/FK property (constant). Returns the frames keyed.
int autorig_snap_key(Scene* s, int rig_object, int module, bool to_fk, int start, int end, int layer);
// A property of a bone changed while the bone keeps its visual place (space switch, isolate): compensated through its
// pose channels. key: keys the property (constant) and the bone's channels at frame, and the old ones at frame - 1.
bool autorig_prop_set_keep(Scene* s, int rig_object, const char* bone, const char* prop, float value, bool key,
                           float frame, int layer);
// The spaces a space-switch property offers (msgids, "World", "Root"...); returns how many. The control's own module
// decides them at generation; this reads the names back from the property's description.
int autorig_space_names(const Scene* s, int rig_object, const char* bone, const char* prop, char names[][32], int cap);
// Selects the controls of a module (extend keeps the selection), or of every module of a side (0, 1, 2).
int autorig_select_module(Armature* rig, int module, bool extend);
int autorig_select_side(Armature* rig, int side, bool extend);

// The character picker's buttons (Bone.picker, front view x / z): the controls where they are, IK controls and poles
// moved out a little from the FK ones. Buttons the rigger moved stay unless reset_custom.
void autorig_picker_layout(Armature* rig, bool reset_custom);

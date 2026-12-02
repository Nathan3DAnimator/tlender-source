// The output of the pose tools on a control rig (plan item AM6): the pose the full-body solver found for the
// character's skeleton (fbik_char.h) written on the rig's CONTROLS, so that what the tools make is what an animator
// would have made on that rig, with keys on the controls he would have keyed.
//
// - A role with an FK control (the auto-rig's "upper_arm_fk.L", Rigify's too): the control takes the orientation that
//   puts its skeleton bone where the solver wants it (the two turn together from the rest pose).
// - The hips move and turn through the control that carries the body (the auto-rig's and Rigify's "torso").
// - "Respect the rig's IK" (on by default): a limb the rig has in IK stays in IK; its IK control and its pole are
//   moved to the pose (the auto-rig's own snap, autorig_snap), and the rig's mode is not changed. Off: only the FK
//   controls are written, and a limb in IK keeps what its IK controls say.
// - What the rig cannot pose is not asked of the solver: a spine the auto-rig holds on its curve (IK_FK 0), a bone
//   with no control that constraints drive. Those joints are locked in the tree and follow.
// - "Bake on the bones" (off by default): the skeleton bones also get, in their own channels, the pose they show, so
//   the pose (and its keys) stands without the control rig, for an export or a rig with its constraints off.
//
// The rig's own tools are untouched: its IK/FK switch, snap and foot roll work as before, and nothing here runs
// unless the pose tools are used.
#pragma once
#include "fbik_char.h"
#include "pose_drag.h"
#include "scene.h"

typedef struct PoseRigOptions {
    bool respect_ik; // limbs in IK are posed through their IK control and pole
    bool bake_bones; // the skeleton bones' own channels take the pose too
} PoseRigOptions;

// --- "Configurar rig" (the Retarget window, 20/11/2026): how each limb of a rig is posed, set by the user ----------------
// For a rig no auto-rig made (a studio's own), or to choose per limb: the mode, the IK control, the pole and the IK/FK
// switch of each limb, and the control that carries the body. An empty name is "found by the rig" (poserig_setup_detect
// says what is found); the FK controls are the map's own (CharRoleMap.control of the limb's roles). Kept in the
// retarget profile (.tlrtp), so another character of the same rig takes it.
typedef enum PoseRigLimbMode {
    PRL_AUTO = 0, // as the window's "Usar o IK do rig" says (FK where the rig has FK; a limb with only IK goes by its IK)
    PRL_FK,       // the limb in FK: its switch to FK, the FK controls take the pose
    PRL_IK,       // the limb in IK: its switch to IK, the IK control to the hand / foot and the pole to the elbow / knee
    PRL_COUNT
} PoseRigLimbMode;
const char* poserig_limb_mode_name(int mode); // msgid
#define POSERIG_LIMBS 4                        // 0 left arm, 1 right arm, 2 left leg, 3 right leg
const char* poserig_limb_name(int limb);       // msgid ("Braço esquerdo"...)
const char* poserig_limb_code(int limb);       // "arm_l", "arm_r", "leg_l", "leg_r"
int poserig_limb_from_code(const char* code);  // -1
typedef struct PoseRigLimb {
    int mode;                              // PoseRigLimbMode
    char ik[TL_BONE_NAME_LEN];             // the IK control (the hand's / the foot's), "" found by the rig
    char pole[TL_BONE_NAME_LEN];           // the pole (the elbow's / the knee's)
    char switch_bone[TL_BONE_NAME_LEN];    // the bone holding the IK/FK property ("" with a property: the object)
    char switch_prop[TL_CURVE_PROP_LEN];   // the property ("": found by the rig)
    float switch_fk, switch_ik;            // its value in FK and in IK
} PoseRigLimb;
typedef struct PoseRigSetup {
    PoseRigLimb limb[POSERIG_LIMBS];
    char body[TL_BONE_NAME_LEN];           // the control that carries the body (moves and turns the hips), "" found
} PoseRigSetup;
void poserig_setup_init(PoseRigSetup* st);     // everything automatic
bool poserig_setup_is_default(const PoseRigSetup* st);
// What the rig itself has for each limb (the rig system's controls and switch, the IK constraints of a rig of its own and
// their targets and poles, a property with "ik" and "fk" in its name on the limb's side), names filled where found; the
// mode stays PRL_AUTO. Also tells whether each limb has FK at all (has_fk[4], may be NULL): a limb whose bones only an IK
// with no switch poses (a studio rig's arm whose IK target is the hand itself) has none.
void poserig_setup_detect(const Scene* s, int object, PoseRigSetup* out, bool* has_fk);
// The limb's IK control / pole / switch as the pose tools use them: the setup's when named, else the rig's (-1 none).
// *fk, *ik (may be NULL): the switch's values.
int poserig_limb_ik_control(const Scene* s, int object, const PoseRigSetup* st, int limb);
int poserig_limb_pole(const Scene* s, int object, const PoseRigSetup* st, int limb);
int poserig_limb_switch(const Scene* s, int object, const PoseRigSetup* st, int limb, float* fk, float* ik);

#define TL_POSERIG_PROPS 512
typedef struct PoseRig {
    Scene* scene;
    int object;
    PoseRigOptions opt;
    // the rig's properties when the action began (a snap clears the foot roll): put back with the pose
    int prop_count;
    int prop_index[TL_POSERIG_PROPS];
    float prop_value[TL_POSERIG_PROPS];
    // what the last write found
    int controls;        // controls posed
    int locked;          // joints the rig cannot pose (they were left out of the solve)
    int ik_limbs;        // limbs in IK moved through their IK control
    int ik_left;         // limbs in IK that stayed as they were (the option off, or a rig whose IK the tool cannot move)
    int baked;           // skeleton bones baked
    int refined;         // times the pose was solved again from what the rig showed (0: the first write was enough)
    // per limb (arm L, arm R, leg L, leg R): how far the rig's knee / elbow turns from the side its pole is put on
    // (its pole angle and bones' roll), as the last settled frame found it; the next frames put the pole there at once
    float side_turn[4];
    // "Configurar rig" (may be NULL: everything found by the rig); poserig_prepare sets each limb's switch by it
    const PoseRigSetup* setup;
    bool limb_ik[4]; // what poserig_prepare decided: the limb goes through its IK (false: FK)
    bool prepared;
    // controls found not to carry their bone to its place (moving them does not move it): left alone after
    int no_carry[64];
    int no_carry_n;
} PoseRig;

// The rig is posed through controls: some role has a control, or the armature has constraints.
bool poserig_is_control_rig(const Armature* a, const CharMap* m);
// The bone that poses a role on this rig: its FK control, a control found by the rig's naming (Rigify's "spine_fk.001",
// "neck", "shoulder.L"), the bone itself when nothing drives it; -1 when the rig cannot pose it.
int poserig_control(const Armature* a, const CharMap* m, int role);
// The bones in `which` (bone_count bytes) posed by their channels as if no constraint moved them (want: those poses,
// armature space, as armature_update_fk gives them), corrected so that the rig as it evaluates gives the same poses:
// a bone that also copies the rotation of another bone of the rig (Copy Rotation / Copy Transforms: a finger's middle
// joint copying a curl control, its tip copying the middle joint) had that rotation added on top of what was written,
// and the tip curled twice. A few passes (each one fixes what the bones before it in the chain now give). Returns how
// many bones it corrected.
int poserig_match_constrained(struct Scene* s, Armature* a, const unsigned char* which, const mat4* want);
// The control that carries the whole body (moves and turns the hips), -1: the hips' own control.
int poserig_body_control(const Armature* a, const CharMap* m);

void poserig_init(PoseRig* r, Scene* s, int object);
// The hooks of a drag on this rig (PoseDrag.hooks; user is the PoseRig).
PoseDragHooks poserig_hooks(PoseRig* r);
// Keeps the rig's properties (call when an action begins); puts them back and evaluates (a cancelled action).
void poserig_begin(PoseRig* r);
void poserig_cancel(PoseRig* r);
// The properties the action changed since poserig_begin: their indices in Scene.rig.props; returns how many.
int poserig_changed_props(const PoseRig* r, int* out, int cap);
// The pieces the hooks call: evaluate the rig with its scene; lock in the tree what the rig cannot pose; write the
// tree's pose on the controls (returns how many controls were posed).
void poserig_evaluate(PoseRig* r, Armature* a);
void poserig_lock_tree(PoseRig* r, Armature* a, const CharMap* m, CharIk* ik);
int poserig_write(PoseRig* r, Armature* a, const CharMap* m, const CharIk* ik);
// The same when the tree was solved again from the pose the rig shows: each control turns by what its skeleton bone
// still has to turn (a rig whose bones do not follow their controls one to one, as Rigify's stretching spine).
int poserig_refine(PoseRig* r, Armature* a, const CharMap* m, const CharIk* ik);
// Every limb (and the auto-rig's spine) the rig has in IK goes to FK keeping the pose it shows: the FK controls take
// the pose and the rig's IK/FK properties go to FK. Returns how many properties changed.
int poserig_limbs_to_fk(PoseRig* r, Armature* a, const CharMap* m);
// Each limb set as its mode says (r->setup, PRL_AUTO: rig_to_fk), keeping the pose the rig shows: a limb to FK (its
// switch to FK, the FK controls take the pose), a limb to IK (its switch to IK, the IK control and the pole go to the
// pose), a limb with no FK (only an IK with no switch) by its IK whatever the mode. rig_to_fk also puts the auto-rig's
// spine in FK. Returns how many switches changed; r->limb_ik[] says what each limb does.
int poserig_prepare(PoseRig* r, Armature* a, const CharMap* m, bool rig_to_fk);
// A rig of its own (no rig system) with an IK/FK switch of its own on a limb that is in IK now (a property a driver reads
// for the influence of the limb's constraints: Delight's D1GQ). Through its IK the retarget cannot reproduce such a
// limb (a stretching IK, Stretch To above it): the Retarget window switches it to FK by itself (rtjob_set_target).
bool poserig_own_switch(const Scene* s, int object);
// A bone of a control rig the tools may key: a control. The rig's inner bones (MCH-, ORG-) never: the rig's own
// evaluation writes on some of them (an IK chain keeps its solution there). The deform bones (DEF-) only when the
// pose was baked on them.
bool poserig_keyable(const Armature* a, int bone, bool baked);
// The handle a control answers to beside the controls of the roles: the control that carries the body (the hips), an
// auto-rig limb's IK control (the hand or the foot) and its pole (the elbow or the knee). -1: none.
int poserig_handle_of_control(const Armature* a, const CharMap* m, int bone);
// How many limbs the rig has in IK now.
int poserig_ik_limb_count(PoseRig* r, const Armature* a, const CharMap* m);

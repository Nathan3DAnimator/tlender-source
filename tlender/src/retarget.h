// Retarget by roles and chains (plan item AM11; it is what the plan's M4b and I14 asked for): the motion of one
// character put on another, whatever each rig calls its bones, however its bones are oriented and rolled, and with
// other proportions and other numbers of bones in the spine, the neck and the tails. One of the optional pose and
// motion tools (rule 15.0 of the plan): nothing in the evaluation of an armature calls it and what it writes is a
// plain pose (and, baked, plain keys on a layer).
//
// HOW IT WORKS
//   Both characters have a character definition (charmap.h): which bone is the hips, the left forearm... The source
//   and the target are compared through their reference pose (pose_ref.h: the canonical T pose), in armature space.
//   Pass 1, by role (FK): the rotation that takes the source's bone from its reference orientation to its orientation
//     now (an armature-space rotation, so the bone's own axes and roll do not matter) is given to the target's bone
//     of the same role on top of ITS reference orientation. The spine and the neck are chains: with other numbers of
//     bones the rotation is resampled along the chain (3 spine bones to 5, 1 neck bone to 2). Generic chains of the
//     two maps with the same name (a tail) are resampled the same way. The hips move by the source's displacement
//     times the ratio of the hip heights (how high the hips rest above the floor).
//   Pass 2, by reach (IK): the full-body solver (fbik_char.h) takes the feet to where the source's feet are in the
//     scaled space (pins: met exactly) and the hands to where the source's hands reach from their shoulders, scaled by
//     the arms' lengths (goals). With equal proportions pass 2 has nothing to do and the pose is pass 1's.
//   Foot contact: a foot that is on the floor and not moving (given by the source, e.g. the side JSON of a BVH, or
//     detected: low and slow) is held where it landed for as long as the contact lasts, so it does not slide; when it
//     lifts, what is left of the hold fades in a few frames.
//
// CONVENTIONS
//   Both in their own armature space, Blender's: the character faces -Y, +X is its left, +Z is up, meters. Quaternions
//   w x y z. A source in other axes (a BVH is Y up) is converted when it is read (io_bvh.h), not here.
//
// HOW TO USE IT
//   From armature to armature (an imported clip onto a rig):
//       Retarget* rt = retarget_new();
//       RetargetParams p; retarget_params_default(&p);
//       retarget_bind(rt, src, src->charmap, dst, dst->charmap, &p);   // once; both rigs' rest poses are read
//       for each frame:
//           (evaluate the source at the frame)
//           retarget_pose(rt, src, src->charmap, dst, dst->charmap, dt, &result);  // dst's pose channels are written
//       retarget_free(rt);
//   From something that is not an armature (live capture, the plan's I15): fill a RetargetSourceRef once (which roles
//   the source has, each role's orientation in the T pose and its joint's place at rest, the floor) and a
//   RetargetSourcePose per frame (each role's orientation and joint now), and call retarget_bind_source and
//   retarget_apply. Nothing else of the source is read.
//   On a scene, with keys on a layer: retarget_bake (below).
//
// The retarget itself is pure (no ImGui, no Scene); retarget_bake.c is the part that works on a Scene.
#pragma once
#include "charmap.h"
#include "fbik_char.h"
#include "pose_drag.h"

typedef enum RetargetHands {
    RTH_FK = 0, // the hands stay where pass 1 leaves them
    RTH_REACH,  // each hand goes to where the source's hand is from its shoulder, scaled by the arms' lengths (default)
    RTH_WORLD,  // each hand goes to the source hand's place in the scaled space (hands on the floor, on a prop)
    RTH_COUNT
} RetargetHands;
const char* retarget_hands_name(int mode); // msgid

// The two ways of doing it (RetargetParams.mode).
//   RETARGET_MODE_ROLES: what is described above (AM11): every role compared through the canonical T pose, the hips
//     scaled by the hip heights, then the full-body solver takes the feet (always) and the hands to the source's.
//   RETARGET_MODE_RGBMOCAP (plan item RG7, the retarget of the RGB MoCap app, retarget/solver.py and calibration.py,
//     ported): each limb bone of the target is turned so that its rest direction (to the next role's joint) lies along
//     the source's rest direction, then takes the source's turn from its rest (the twist of the rest is kept); the
//     trunk, the neck and the head take the source's turn from rest as they are; the thighs and the shins are compared
//     through a common reference (each one pointing straight down, the front kept); the feet and the toes through
//     their soles (forward along the ground, up). The hips move by the source's displacement from its rest times the
//     ratio of the legs' lengths (hip to knee plus knee to ankle), from the target's own rest height. Then, only for a
//     foot on the floor (contacts given by the source or detected), the foot is held where it landed (rolling from
//     the heel to the toe as the heel lifts) with its sole on the floor: the hips go up or down as little as the legs
//     need (a plan that keeps the knees bent as they were), sideways only if a foot is still out of reach, and each
//     leg is solved by two joints of fixed length with the knee's pole from the thigh's front, never straighter than
//     the source's knee allows; the foot keeps its turn. A foot that lifts goes back to the plain rotations in 0.2 s;
//     a free foot under the floor is raised. Bones are never stretched; the hands stay as the rotations leave them
//     unless `hands` asks for more.
typedef enum RetargetMode {
    RETARGET_MODE_ROLES = 0,
    RETARGET_MODE_RGBMOCAP,
    RETARGET_MODE_COUNT
} RetargetMode;
const char* retarget_mode_name(int mode); // msgid

typedef struct RetargetParams {
    int mode;              // RetargetMode (retarget_params_default: RETARGET_MODE_RGBMOCAP)
    bool ik_feet;          // pass 2 on the feet (on)
    int hands;             // RetargetHands (RTH_FK; RTH_REACH in RETARGET_MODE_ROLES' defaults)
    bool foot_contact;     // feet in contact are held in place (on)
    bool floor_clamp;      // no ankle goes below its standing height (on)
    bool fingers;          // the fingers are retargeted too, where both have them (on)
    bool limits;           // the target's joint limits hold in pass 2 (off: a clip is taken as it is)
    bool source_rest_neutral; // RETARGET_MODE_RGBMOCAP: the source's rest is its natural stance, its legs count as
                              // parallel (an RGB MoCap FBX: its rest is the registered neutral of the person); off: the
                              // source's legs are straightened like the target's (their rest directions taken as they are)
    float scale;           // 0: the ratio of the hip heights; else this
    float contact_height;  // how far above its standing height an ankle still counts as on the floor, in hip heights
                           // of the source (0: 0.06)
    float contact_speed;   // below this speed the foot counts as still, in hip heights of the source per second (0: 0.25)
    int release_frames;    // how many frames the hold of a foot that lifted takes to fade (0: 4)
    // RG7 (the Retarget window): in place, the source's hips are kept over their rest place on the floor (their
    // height and every turn stay): the character walks on the spot, its feet slide back under it as on a treadmill, so
    // no foot is held (the contacts are not used)
    bool in_place;
    // RG7, the adjustment per bone: a turn per role of the TARGET, in degrees about the bone's own X (bend), Y (twist,
    // along the bone) and Z (side) axes, put after pass 1 (the bones below follow it, as a turn of the bone in Pose
    // Mode would). Pass 2 solves a held leg again: an adjustment of a thigh or a shin shows while the foot is free.
    // All zero: none.
    float role_offset[CR_COUNT][3];
} RetargetParams;
void retarget_params_default(RetargetParams* p); // RETARGET_MODE_RGBMOCAP, hands as the rotations leave them
void retarget_params_roles(RetargetParams* p);   // RETARGET_MODE_ROLES with its own defaults (AM11: hands reach)

#define RT_CHAINS 8
#define RT_CHAIN_BONES 32

// The source at rest: what the retarget compares its poses with.
typedef struct RetargetSourceRef {
    bool has[CR_COUNT];
    float ref[CR_COUNT][4];  // the role's orientation in the canonical T pose (pose_ref.h), source space
    vec3 rest_pos[CR_COUNT]; // the role's joint (the head of its bone) at rest
    float floor;             // the height of the floor the source stands on at rest
    // the role bone's orientation at rest, source space (RETARGET_MODE_RGBMOCAP compares with it); all zero: not known,
    // ref[] stands for it
    float rest_rot[CR_COUNT][4];
} RetargetSourceRef;

// The source at a frame.
typedef struct RetargetSourcePose {
    bool has[CR_COUNT];
    float quat[CR_COUNT][4]; // the orientation of the role's bone now, source space
    vec3 pos[CR_COUNT];      // the role's joint now
    bool has_contact;        // contact[] is given by the source (else it is detected)
    bool contact[2];         // the left and the right foot are on the floor
    // generic chains paired at bind time: per bone, the rotation from its rest orientation to its orientation now
    int chain_len[RT_CHAINS];
    float chain_delta[RT_CHAINS][RT_CHAIN_BONES][4];
    // RETARGET_MODE_RGBMOCAP over a whole clip: the feet's plan (retarget_plan_feet); has_plan false: frame by frame (a
    // foot is held where it landed)
    bool has_plan;
    bool planned[2];      // the foot has a goal this frame (held, or easing into or out of a stance)
    vec3 plan_offset[2];  // where its ankle goes from where pass 1 puts it, target space
} RetargetSourcePose;

typedef struct RetargetResult {
    int roles;           // target roles that took the source's rotation
    int chain_bones;     // target bones of generic chains posed
    int limited_bones;   // bones the rig's own local limits (Limit Rotation / Location) held back this frame
    bool solved;         // pass 2 ran (false: pass 1 already met every target)
    int iterations;
    bool contact[2];     // the feet held this frame
    float foot_error[2]; // how far each ankle ended from its target, meters (0 when the foot has no target)
    float hand_error[2]; // the same for the wrists
    vec3 hip_shift;      // RETARGET_MODE_RGBMOCAP: how far the contacts moved the hips from where the ratio put them
    int ik_legs;         // RETARGET_MODE_RGBMOCAP: legs solved by two joints this frame
} RetargetResult;

typedef struct Retarget Retarget;
Retarget* retarget_new(void);   // NULL without memory
void retarget_free(Retarget* rt); // NULL is fine

// Binds a source armature to a target armature: both at rest are read (the armatures need not be posed in any way).
// false when either has no hips in its map. The maps' reference orientations are measured here (charpose_update
// need not have been called).
bool retarget_bind(Retarget* rt, const Armature* src, const CharMap* sm, const Armature* dst, const CharMap* dm, const RetargetParams* p);
// The same for a source that is not an armature. No generic chains.
bool retarget_bind_source(Retarget* rt, const RetargetSourceRef* src, const Armature* dst, const CharMap* dm, const RetargetParams* p);
// What retarget_bind reads of a source armature, for whoever wants to keep or edit it.
void retarget_source_ref(const Armature* src, const CharMap* sm, RetargetSourceRef* out);
// The pose of a bound source armature now (armature_update, or its scene's evaluation, first).
void retarget_source_pose(const Retarget* rt, const Armature* src, const CharMap* sm, RetargetSourcePose* out);

// A control rig is posed through its controls (pose_rigout.h fills these, as for a drag); all NULL: a plain skeleton.
void retarget_set_hooks(Retarget* rt, const PoseDragHooks* hooks);
// Forgets the feet held and the last frame's foot places (before a clip is played again from its start).
void retarget_reset(Retarget* rt);
// Takes new adjustments per bone (RetargetParams.role_offset) without binding again (a preview while a slider moves).
void retarget_set_role_offsets(Retarget* rt, const RetargetParams* p);

// One frame: the target's pose channels are written (FK channels of the bones posed for the roles, the hips' place,
// the bones of the paired chains) and the target is left evaluated. dt: the seconds since the last call (the foot
// contact is detected from the feet's speed; 0: no detection this frame). res may be NULL.
bool retarget_apply(Retarget* rt, const RetargetSourcePose* sp, Armature* dst, const CharMap* dm, float dt, RetargetResult* res);
// retarget_source_pose + retarget_apply.
bool retarget_pose(Retarget* rt, const Armature* src, const CharMap* sm, Armature* dst, const CharMap* dm, float dt, RetargetResult* res);

// --- A whole clip at once (RETARGET_MODE_RGBMOCAP; retarget_bake does this) ------------------------------------------------------
// The RGB MoCap plans the feet over the whole take (contact_trajectory.py): each stance's anchor is where the plain
// rotations put the foot's support point over the whole stance (the median, rolling from the heel to the toe as the
// weight moves: rolling_anchor), and the correction eases in before and out after each stance (a cubic Hermite of up
// to half a second: contact_offsets). The same here: a first pass takes each frame's feet (retarget_foot_sample), the
// plan is made (retarget_plan_feet) and each frame's RetargetSourcePose carries its part (has_plan, planned,
// plan_offset) into retarget_apply, with the contacts given (has_contact).
typedef struct RetargetFootSample {
    bool ok;          // the foot is in the target's tree
    vec3 ankle, toe;  // where pass 1 puts them, target space
    float weight;     // what it stands on: 0 the heel, 1 the toe, a half when flat
    float ground;     // how far its sole is above the floor
} RetargetFootSample;
// The feet as pass 1 (the rotations alone) leaves them at a frame: the target is posed so; the retarget's state
// through time (holds, the hips' last shift) is kept as it was. false when the retarget cannot pose the frame.
bool retarget_foot_sample(Retarget* rt, const RetargetSourcePose* sp, Armature* dst, const CharMap* dm, RetargetFootSample out[2]);
// The feet's plan of a clip: frames samples (two per frame), contact two bytes per frame (left, right), flight one
// byte per frame (nothing eases into a jump; NULL: none). Writes planned (two bytes per frame) and offset (two per
// frame).
void retarget_plan_feet(const RetargetFootSample* samples, const unsigned char* contact, const unsigned char* flight, int frames, float fps,
                        unsigned char* planned, vec3* offset);
// Whether a source foot counts as on the floor now (what retarget_apply detects when the source gives no contacts):
// low over its standing height and slow since the last frame.
bool retarget_detect_contact(const Retarget* rt, int side, vec3 foot_now, vec3 foot_prev, float dt);
// How far the source's clip walks above its rest floor (meters of the source, below: negative): retarget_source_pose
// takes it off every position, on every frame. A video's mocap walks a few centimeters above or below the skeleton's
// rest floor: against the rest floor no foot was ever low enough to be held (the character slid with the mocap, 30 to
// 50 cm a step), and lowering only the frames with a foot held threw the hips 16 cm between those and the others.
void retarget_set_source_lift(Retarget* rt, float lift);
// retarget_detect_contact with its two limits scaled (the height above the floor and the speed): a foot already held
// stays held up to looser limits (hysteresis), so a mocap foot creeping near the speed limit is not let go and caught
// again a few centimeters further on every few frames.
bool retarget_detect_contact_ex(const Retarget* rt, int side, vec3 foot_now, vec3 foot_prev, float dt, float height_k, float speed_k);
// The source's hip height above its rest floor (meters of the source; 0 when unbound).
float retarget_source_hip_height(const Retarget* rt);
// The source's rest floor and each ankle's height above it (the bound source; 0 when unbound).
float retarget_source_floor(const Retarget* rt);
float retarget_source_ankle(const Retarget* rt, int side);

// --- Measures ------------------------------------------------------------------------------------------------------------------
float retarget_scale(const Retarget* rt); // target meters per source meter
// A place of the source in the target's space: the displacement from the source's hips at rest times the scale, the
// height above the floor times the scale.
vec3 retarget_map_point(const Retarget* rt, vec3 source_point);
// How far the target's joints are from where the source's joints are in the scaled space, over the roles both have
// (dst evaluated): the largest distance, its role, and the mean. With equal proportions this is the error of the
// retarget; with other proportions the joints inside the limbs cannot all coincide, and this says by how much.
float retarget_position_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, int* worst_role, float* mean);
// The largest angle (radians) between a target bone's turn from its reference orientation and the source's, over the
// roles both have, leaving out the roles pass 2 moves (legs, arms, hips, spine) when `outside_ik` is set.
float retarget_rotation_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, bool outside_ik, int* worst_role);
// The same for one role: the angle between the target bone's turn from its reference and the source's (0 when either
// does not have the role).
float retarget_role_rotation_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, int role);
// Where the last frame solved put a role's joint (the target's armature space): false when the tree has no joint for it.
bool retarget_solved_joint(const Retarget* rt, int role, vec3* pos);
// What the target's file left posed between its joints back to rest (retarget_apply does it first, each frame): a bone
// without a role between a joint and the joint above it (all its channels), and a joint's own location and scale. Only
// where the joints hang from each other through such bones. mask (bone_count bytes, may be NULL) marks the bones that
// were not at rest; the count of those is returned (the bake keys them, so the old values do not come back).
int retarget_rest_between_joints(Armature* a, const CharMap* m, unsigned char* mask);

// --- On a scene (retarget_bake.c) -------------------------------------------------------------------------------------------------
typedef struct Scene Scene;
typedef struct RetargetBakeArgs {
    int src_object, dst_object;   // armature objects, each with a character definition
    int frame_start, frame_end, step; // the frames of the scene to bake (step 0: 1)
    int layer;                    // the animation layer the keys go to (it exists and is not locked)
    RetargetParams params;
    // the feet's contacts given by the source (the side JSON of a BVH): two bytes per frame (left, right) from
    // contact_first on; NULL: detected
    const unsigned char* contacts;
    int contact_first, contact_count;
    bool skeleton_only;           // a control rig is NOT posed through its controls: only FK controls / bones are written
    bool rig_to_fk;               // a control rig's limbs (and the auto-rig's spine) in IK are switched to FK first, keeping
                                  // the pose they show: every joint can then be posed (the rig's IK/FK properties change)
    // "Configurar rig" (pose_rigout.h; NULL: the above alone): each limb FK or IK by its mode (PRL_AUTO: rig_to_fk), the
    // IK control, pole, switch and body control the user named; a limb with only an IK goes by it (poserig_prepare)
    const struct PoseRigSetup* rig_setup;
} RetargetBakeArgs;
typedef struct RetargetReport {
    int frames;                 // frames baked
    int bones_keyed, keys;      // target bones that got keys, and curves keyed in all
    int roles, chain_bones;     // of the last frame
    int limited_bones, limited_frames; // the most bones the rig's local limits held back in a frame, and in how many frames
    int locked_joints;          // joints of the target the rig does not let be posed (a spine held on its curve): they
                                // stayed as they were; rig_to_fk frees them
    int ik_limbs;               // limbs of a control rig posed through their IK control
    int contact_frames[2];      // frames each foot was held
    float worst_foot_error, worst_hand_error; // meters, over the bake
    float worst_position_error, mean_position_error; // retarget_position_error over the bake
    float foot_slide;           // the fastest a held foot of the TARGET moved along the floor, meters per second
    double ms_per_frame;        // the retarget alone (bind, pose and solve), not the scene's evaluation nor the keys
} RetargetReport;
// Retargets the source object's animation onto the target object over the frames and keys the bones the retarget
// poses, every frame of the step, on the layer (plain rotation keys, and location keys on the hips or the control
// that carries the body): the keys are solved so that the layers evaluate to the retargeted pose. The scene comes
// back at its current frame. Returns the frames baked; 0 when there is nothing to do (no maps, no hips, a locked
// layer). rep may be NULL.
int retarget_bake(Scene* s, const RetargetBakeArgs* args, RetargetReport* rep);
// The same frame by frame without keys, for a preview: the target takes the pose of the scene's current evaluation of
// the source. rt bound by retarget_bake_bind. Returns false when there is nothing to do.
bool retarget_bake_bind(Scene* s, int src_object, int dst_object, const RetargetParams* p, Retarget* rt);

// The plan of a clip on a scene (retarget_bake.c): the contacts of every frame (given, carried by the source's action
// or detected) and the feet's plan, made once so that a preview frame by frame poses each frame as the bake would.
// NULL when the mode needs none (RETARGET_MODE_ROLES, the feet's IK or the contacts off, in place) or without memory.
// The scene is evaluated at the frames of the range (bring it back to its frame afterwards) and rt is reset; the time
// the retarget itself took is added to *spent_s (may be NULL).
typedef struct RetargetPlan RetargetPlan;
RetargetPlan* retarget_plan_clip(Scene* s, const RetargetBakeArgs* args, Retarget* rt, double* spent_s);
void retarget_plan_free(RetargetPlan* plan); // NULL is fine
// A frame's part of the plan put in sp (has_contact, contact, has_plan, planned, plan_offset); false for a frame
// outside the plan's range or off its step (sp is left as it was).
bool retarget_plan_frame(const RetargetPlan* plan, int frame, RetargetSourcePose* sp);

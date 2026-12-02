// The Retarget window's work without the window (plan RG, item RG7: the intuitive retarget, PC and Mobile): which
// armature is the source and which the target, each one mapped by itself (the library of skeletons, else the
// analyzer), the state of each role on each side (the colors of the silhouettes), the clip's frames (an RGB MoCap
// FBX's reference frame left out), and the bake into a new action or a new layer, one clip or several (batch).
//
// Pure (no ImGui, no App): the window (ui_retarget_window.c) and the tests (tlender_tests rg-window) call it. It does
// not depend on Preferences > Animation > Pose and motion: the window works with the switch off.
#pragma once
#include <stdint.h>

#include "pose_rigout.h"
#include "retarget.h"

typedef struct Scene Scene;

// Where "Bake" puts the keys.
typedef enum RtjBakeTo {
    RTJ_BAKE_NEW_ACTION = 0, // a new action on the target's base layer (the action it had stays in the file)
    RTJ_BAKE_NEW_LAYER,      // a new override layer "Retarget: <source>" over what the target has
    RTJ_BAKE_COUNT
} RtjBakeTo;
const char* rtjob_bake_to_name(int bake_to); // msgid

// A role on one side of the window.
typedef enum RtjRoleState {
    RTJ_ROLE_UNUSED = 0, // no bone, and nothing needs it (grey)
    RTJ_ROLE_OK,         // mapped and sure (green)
    RTJ_ROLE_DOUBT,      // mapped in doubt: below 80% (yellow)
    RTJ_ROLE_MISSING,    // no bone and it is needed: a main role, or the other side has it and its motion is lost (red)
    RTJ_ROLE_STATE_COUNT
} RtjRoleState;
const char* rtjob_role_state_name(int state); // msgid
// The color of a state, packed as ImGui's IM_COL32 (a << 24 | b << 16 | g << 8 | r).
uint32_t rtjob_role_color(int state);

typedef struct RetargetJob {
    int src, dst;           // armature objects (-1: none)
    RetargetParams params;
    int frame_start, frame_end, step; // the frames baked and previewed
    int bake_to;            // RtjBakeTo
    bool rig_to_fk;         // the bake switches a control rig's IK limbs (and the auto-rig's spine) to FK first
    PoseRigSetup rig;       // "Configurar rig": each limb's mode (automatic: rig_to_fk), IK control, pole, switch; the body
    // the source as it came
    bool rgbmocap;          // an RGB MoCap FBX (its properties rgbmocap_skeleton...): source_rest_neutral is on
    bool reference_frame;   // its first key is the rest pose (rgbmocap_reference_frame): the range starts after it
    char rest_src[8], rest_dst[8]; // the rest poses read ("T", "A", "other", "": unknown)
    // the face (retarget_face.h, onda RG 3; NULL: none): baked with the body, on the same layer or into new actions
    struct RtFace* face;
} RetargetJob;

void rtjob_init(RetargetJob* j); // nothing picked, the retarget's defaults (RETARGET_MODE_RGBMOCAP), bake to a new action

// An armature object gets a character definition with hips when it has none: the library's ready map when it is a
// known skeleton (Mixamo, SOMA, SMPL, the RGB MoCap's...), else the analyzer's. *how (may be NULL): 0 it had one, 1
// the library, 2 the analyzer, -1 nothing found. true when the map has hips.
bool rtjob_map_armature(Scene* s, int object, int* how);
// Per bone of the armature object (out: bone_count bytes), 1 when a mesh it deforms has weights in the bone's group.
// true when that tells the skin apart where the bones' own flags do not (every bone flagged as deforming, as an FBX
// exported with its controls has them, but only some skinned): then the analyzer looks at those (charmap_analyze_ex).
bool rtjob_skin_bones(const Scene* s, int object, unsigned char* out);
// The same; hung: the bones that meshes hang from (Bone parenting, an animatronic's rigid parts) and their deforming
// ancestors count as skin too.
bool rtjob_skin_bones_ex(const Scene* s, int object, unsigned char* out, bool hung);
// The analyzer's map of an armature object, the best of three readings of its skin (with the hung parts, the weights
// alone, every bone): hips, then the fewest main roles missing, then the most roles. hints: a map whose hand-picked roles
// stay (may be NULL). False when none was made.
struct CharAnalysis;
bool rtjob_analyze(Scene* s, int object, const CharMap* hints, CharMap* out, struct CharAnalysis* rep);
// The source: mapped, its clip's frames read (the reference frame of an RGB MoCap FBX left out), source_rest_neutral
// on for an RGB MoCap FBX. object -1 clears it. false when it is not an armature or gets no hips.
bool rtjob_set_source(RetargetJob* j, Scene* s, int object);
// The target: an armature whose bones copy themselves from another armature (rtjob_driver) gives its place to that one.
// rig_to_fk starts on for every target (the rig's IK off: its limbs go to FK; "Usar o IK do rig" in the window turns it off).
bool rtjob_set_target(RetargetJob* j, Scene* s, int object);
// The armature object that drives this one (half of its bones or more copy themselves from that one's bones by
// constraints: a game rig's skin skeleton under the animator's rig); -1: none.
int rtjob_driver(const Scene* s, int object);
// Both picked, different, each with a map with hips.
bool rtjob_ready(const RetargetJob* j, const Scene* s);
// The armature object that most looks like the character to receive the motion: another armature than `src` with a
// mesh skinned to it, not a motion capture skeleton; -1 when the scene has none.
int rtjob_suggest_target(const Scene* s, int src);
// An armature object that is a clip of motion (an imported mocap): it has keys on its bones and no mesh deformed by
// it, or it is an RGB MoCap FBX. Importing one offers the Retarget window.
bool rtjob_is_mocap_clip(const Scene* s, int object);

// A role's state on the side of `object`, `other` being the other side (-1: none).
int rtjob_role_state(const Scene* s, int object, int other, int role);
// How many roles of each state a side has (counts[RTJ_ROLE_STATE_COUNT]).
void rtjob_role_counts(const Scene* s, int object, int other, int* counts);

// The frames a clip has keys on: action -1 is the object's own (every layer). false without keys.
bool rtjob_clip_range(const Scene* s, int object, int action, int* first, int* last);
// The actions of the scene that animate the source's bones (half of their bone curves name its bones, at least one):
// the clips a batch can bake. Returns how many (at most cap written; out may be NULL to count).
int rtjob_source_actions(const Scene* s, int object, int* out, int cap);

// The adjustment per bone (RetargetParams.role_offset): degrees about the target bone's X, Y, Z.
void rtjob_set_offset(RetargetJob* j, int role, float x, float y, float z);
bool rtjob_has_offset(const RetargetJob* j, int role);
void rtjob_clear_offsets(RetargetJob* j);

// Bakes the source's clip onto the target over the job's frames, into a new action or a new layer (j->bake_to); the
// face (j->face, when rtface_ready) with it: its bones in the same action / layer, its meshes' shape keys in new actions
// of their own (or the same layer). A face alone (no body ready) bakes too. rep->bones_keyed counts the body's bones;
// *out_face (may be NULL) the face's report.
// contacts: the feet's contacts given with the source (a BVH's JSON), two bytes per frame from contact_first; NULL:
// carried by the source's action or detected. Returns the frames baked (0: nothing changed: no layer or action is
// left behind). *out_layer / *out_action (may be NULL): where the keys went (-1 for the one not used).
int rtjob_bake(const RetargetJob* j, Scene* s, const unsigned char* contacts, int contact_first, int contact_count, RetargetReport* rep,
               int* out_layer, int* out_action);
struct RtfBakeReport;
const struct RtfBakeReport* rtjob_last_face_bake(void); // the face of the last rtjob_bake (frames 0: none)
// Several clips of the source (actions), each baked into a new action of the target named after the clip, over the
// clip's own frames. The source gets back the action it had; the target is left with the last one baked on its base
// layer. Returns how many were baked; out_actions[k] the new action of actions[k] (-1: not baked).
int rtjob_bake_batch(const RetargetJob* j, Scene* s, const int* actions, int count, int* out_actions, RetargetReport* last);

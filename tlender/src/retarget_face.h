// The face in the Retarget window (onda RG 3, the user's request of 20/11/2026: "tanto rig para shape keys como para
// controles com ossos, e um menu intuitivo para assimilar um a cada um"). PC and Mobile; pure (no ImGui, no App): the
// window's Face part (ui_retarget_face.c) and the tests (tlender_tests rg-rosto) call it.
//
// SOURCE: the mocap's face as the 52 ARKit values per frame, from
//  - a file: the RGB MoCap's "<take>_face.txt" (rgbmocap_face_v1) or a Live Link Face CSV (io_face_anim.h);
//  - the Mocap tab's tracking (face_capture.npz through mocap_face_capture.h: the same FaceAnim rows);
//  - a mesh with ARKit-named shape keys that are animated (the values read from the scene at each frame).
// TARGET: the character's face of any kind (mocap_retarget.h's mrt_face_detect): shape keys with any names, face bones
//  or controls (Auto-Rig Pro, Rigify's face, game rigs, bones driving shape keys by drivers) or both.
// THE MAP: mocap_retarget.h's MrtMapEntry list (MrtProfile.map), each of the 52 expressions onto one or more targets: a
//  shape key (from/to, curve) or a bone's channel (location or rotation, X/Y/Z of the armature or of the bone itself,
//  from/to, curve). "Map automatically" is mrt_face_auto_map (ARKit names, the VRM / CC aliases, the jaw, the eyes, the
//  tongue and Auto-Rig Pro's controls by its own map); an entry found by an exact ARKit name is sure, the others are
//  suggestions until the user confirms or edits them.
// Each frame of the preview and of the bake the face goes through the map (mrt_face_frame in map mode); the bake keys
// what the map drives (shape key values on the meshes, the bones' location and rotation) next to the body's keys.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_face_anim.h"
#include "mocap_retarget.h"

typedef struct Scene Scene;

typedef enum RtfSourceKind {
    RTF_SRC_NONE = 0,
    RTF_SRC_FILE,  // a .txt (RGB MoCap) or .csv (Live Link Face)
    RTF_SRC_MOCAP, // the Mocap tab's face tracking
    RTF_SRC_MESH,  // a mesh with ARKit shape keys, animated in the scene
    RTF_SRC_COUNT
} RtfSourceKind;
const char* rtface_source_name(int kind); // msgid

// The expressions' groups (the window's list)
typedef enum RtfGroup { RTF_G_EYES = 0, RTF_G_BROWS, RTF_G_MOUTH, RTF_G_JAW, RTF_G_CHEEKS, RTF_G_NOSE, RTF_G_TONGUE, RTF_G_COUNT } RtfGroup;
const char* rtface_group_name(int group); // msgid
int rtface_expr_group(int expr);          // the group of an ARKit value (face_arkit_name order); RTF_G_COUNT for an own one

// An expression's state in the list
typedef enum RtfExprState {
    RTF_EXPR_NONE = 0,  // no target (grey)
    RTF_EXPR_OK,        // a target confirmed (green)
    RTF_EXPR_SUGGESTED, // only suggestions of "Map automatically" (yellow)
    RTF_EXPR_STATE_COUNT
} RtfExprState;
const char* rtface_expr_state_name(int state); // msgid
uint32_t rtface_expr_color(int state);         // IM_COL32 packing, as rtjob_role_color

typedef struct RtFace {
    bool on;                 // the face goes with the preview and the bake (on once both sides have a face)
    // the source
    int src_kind;            // RtfSourceKind
    char src_label[256];     // the file, the project or the mesh shown
    FaceAnim anim;           // RTF_SRC_FILE / RTF_SRC_MOCAP: the rows
    bool has_anim;
    float anim_fps;          // the scene's frame rate the rows go at (faceanim_apply's rule: the file's frame + 1)
    int src_mesh;            // RTF_SRC_MESH: the mesh object (-1)
    // the target
    int dst;                 // the object whose face receives (an armature, or a mesh): -1
    MrtFaceInfo fi;          // its face (mrt_face_detect)
    MrtProfile* prof;        // the map, the gain and the smoothing (face_mode MAP); allocated by rtface_init
    // the rows by scene frame: ns rows with values (or the reference), sorted, row_of[k] the FaceAnim row of frame_of[k]
    int ns;
    int *frame_of, *row_of;
    // working state
    MrtFace* applier;        // built from prof when needed (rtface_dirty drops it)
    bool applier_test;       // built for a test (no smoothing in time)
    MfFrame* fr;             // the frame handed to the applier
    // the target as it was before the face moved it (the preview and the test give it back)
    bool snap;
    int snap_count;
    struct RtfSnapKey { int obj, key; float value; } * snap_keys;
    struct RtfSnapBone { int bone; vec3 loc, scale; float quat[4]; } * snap_bones;
    int snap_bone_count;
} RtFace;

void rtface_init(RtFace* f);
void rtface_free(RtFace* f);
void rtface_dirty(RtFace* f); // the map changed: the applier is built again on the next pose

// --- The source ------------------------------------------------------------------------------------------------------
void rtface_clear_source(RtFace* f);
// A .txt / .csv from the disk. false with err (translated).
bool rtface_set_source_file(RtFace* f, const char* path, float scene_fps, char* err, size_t cap);
// Rows made elsewhere (the Mocap tab's tracking): the face takes them over (anim emptied). label shown in the window.
bool rtface_set_source_anim(RtFace* f, FaceAnim* anim, float fps, int kind, const char* label);
// A mesh object with ARKit-named shape keys (at least one). false when it has none.
bool rtface_set_source_mesh(RtFace* f, const Scene* s, int mesh_object);
int rtface_mesh_arkit_keys(const Scene* s, int mesh_object); // shape keys of a mesh with an ARKit name (aliases not)
bool rtface_has_source(const RtFace* f);
// The values at a scene frame (52, 0..1). A file's frame without a face holds the last one before it; before the
// first one there is no face (false). A mesh source reads its keys as the scene is evaluated now.
bool rtface_sample(const RtFace* f, const Scene* s, int frame, float arkit[FACEANIM_CHANNELS]);
// The scene frames the source covers (a mesh source: its keys' curves). false: unknown.
bool rtface_source_range(const RtFace* f, const Scene* s, int* first, int* last);

// --- The target ------------------------------------------------------------------------------------------------------
// The target's face: detected; when keep_map is false (another character) the map is made automatically. false when
// the object has no face (no shape keys, no face bones): the map is emptied.
bool rtface_set_target(RtFace* f, Scene* s, int object, bool keep_map);
// "Map automatically": the map made again from the names. Returns the entries made.
int rtface_auto_map(RtFace* f, Scene* s);
bool rtface_has_target(const RtFace* f);
// The target's shape keys (names, unique, in the order of the meshes) and bones: the window's lists.
int rtface_target_keys(const RtFace* f, const Scene* s, const char** names, int cap);
bool rtface_target_has_key(const RtFace* f, const Scene* s, const char* name);
bool rtface_target_has_bone(const RtFace* f, const Scene* s, const char* name);

// --- The map ---------------------------------------------------------------------------------------------------------
int rtface_expr_state(const RtFace* f, const Scene* s, int expr);
void rtface_counts(const RtFace* f, const Scene* s, int counts[RTF_EXPR_STATE_COUNT]);
// The entries of an expression (indices into prof->map). Returns how many (at most cap written).
int rtface_entries(const RtFace* f, int expr, int* out, int cap);
// A shape key onto an expression (0..1 by default) / a bone's channel (kind MRT_FT_BONE_ROT degrees or
// MRT_FT_BONE_LOC meters, axis 0..2, amount at 1). Confirmed (sure). Returns the entry, -1 when the map is full or the
// target is not on the character. The same target twice on one expression is the one entry.
int rtface_add_key(RtFace* f, const Scene* s, int expr, const char* key);
int rtface_add_bone(RtFace* f, const Scene* s, int expr, const char* bone, int kind, int axis, float amount);
void rtface_remove_entry(RtFace* f, int entry);
int rtface_clear_expr(RtFace* f, int expr); // its entries removed; returns how many
int rtface_clear_all(RtFace* f);            // every entry removed (no expression linked); returns how many
void rtface_confirm_expr(RtFace* f, int expr); // its suggestions become sure
// A name with its side swapped (".l" <-> ".r", "_L" <-> "_R", "Left" <-> "Right", "left" <-> "right", "L_" <-> "R_"...);
// false when it has no side.
bool rtface_mirror_name(const char* in, char* out, size_t cap);
int rtface_mirror_expr(int expr); // eyeBlinkLeft <-> eyeBlinkRight; -1 for a central one
int rtface_mirror_expr_of(const RtFace* f, int expr); // the same, and an own one by its mirrored name ("Orelha.L")
// The expression's entries copied onto its mirror (the targets by their mirrored names when the character has them,
// a move along X and a turn about Y/Z of the armature flipped). The mirror's old entries are replaced. Returns the
// entries made; -1 for a central expression.
int rtface_mirror(RtFace* f, const Scene* s, int expr);
// Every expression of one side (1: the left onto the right, 2: the right onto the left). Returns the entries made.
int rtface_mirror_side(RtFace* f, const Scene* s, int from_side);

// --- The modular face (20/11/2026): the character's own expressions and what feeds them ---------------------------------
// Besides the 52 named as ARKit's, the character has expressions of its own (an ear, a snout, one ARKit has not), in
// groups (a built-in group's name puts it there; any other is a group of its own). Each links to shape keys and bones as
// the 52 do. What feeds an expression from the source is a list of routes (many to many: one ARKit value feeds several
// expressions, an expression sums several values, each with a weight and a curve); a built-in expression without routes
// takes the source's value of its own name. All of it is in the map (MrtProfile.map, mocap_retarget.h) and so in the
// profiles: a second character of the same rig gets it by itself.
bool rtface_expr_is_own(int expr); // expr >= MRT_EXPR_ARKIT
int rtface_expr_count(const RtFace* f); // 52 + the own ones (their indices MRT_EXPR_ARKIT.. in a row)
const char* rtface_expr_name(const RtFace* f, int expr); // an ARKit name or the own one's; "" when there is none
// The group an expression is listed in: a built-in one's (RtfGroup), an own one's when its group is a built-in group's
// name (msgid or translated), else -1 with its group's text in `custom` ("" : none, shown as "Próprias").
int rtface_expr_list_group(const RtFace* f, int expr, char* custom, size_t cap);
int rtface_expr_find(const RtFace* f, const char* name); // ARKit's or an own one's (exact), -1
// A new own expression (a name not taken, at most MRT_EXPR_OWN_MAX). Returns its index, -1.
int rtface_expr_add(RtFace* f, const char* group, const char* name);
bool rtface_expr_rename(RtFace* f, int expr, const char* name); // own ones only; false when the name is taken
bool rtface_expr_set_group(RtFace* f, int expr, const char* group);
// An own expression removed with its links and routes (the ones after it move down one). false for a built-in one.
bool rtface_expr_remove(RtFace* f, int expr);
// The routes into an expression (indices into prof->map); routed: it has any (else a built-in takes its own name's).
int rtface_routes(const RtFace* f, int expr, int* out, int cap);
bool rtface_expr_routed(const RtFace* f, int expr);
int rtface_routes_from(const RtFace* f, int arkit, int* out, int cap); // the routes a source value feeds
// A source value (ARKit) onto an expression at a weight (its value at the source's 1). The first route of a built-in
// expression keeps what it had: its own name's value comes in as a route too (unless that is the one added). The same
// source twice is one route. Returns the route, -1.
int rtface_route_add(RtFace* f, int expr, int arkit, float weight);
int rtface_routes_reset(RtFace* f, int expr); // its routes removed (a built-in one takes its own name's again)
// The expressions' values for a set of the source's values (the routes), MRT_EXPR_TOTAL of them.
void rtface_expr_values(const RtFace* f, const float arkit[FACEANIM_CHANNELS], float* out);
// A preset (mrt_face_preset_*) onto the target: the built-in expressions' links made from it. Returns the entries.
int rtface_apply_preset(RtFace* f, Scene* s, int preset);
// A shape key of the target moved by a driver from a bone (a face panel's slider): which bone and channel.
bool rtface_key_drive(const RtFace* f, Scene* s, const char* key, MrtKeyDrive* out);
bool rtface_key_driven(const RtFace* f, const Scene* s, const char* key); // only whether a driver writes it (cheap)

// --- On the character ------------------------------------------------------------------------------------------------
// The target posed by a set of values (no keys); the first call takes the snapshot rtface_restore gives back.
bool rtface_apply(RtFace* f, Scene* s, const float arkit[FACEANIM_CHANNELS]);
// The source's frame on the target (rtface_sample + rtface_apply). false when there is no face at that frame.
bool rtface_pose_frame(RtFace* f, Scene* s, int frame);
// "Test": only one of the character's expressions at value v, every other at 0 (the routes skipped).
bool rtface_test(RtFace* f, Scene* s, int expr, float v);
// The target's shape keys and bones as they were before the first rtface_apply.
void rtface_restore(RtFace* f, Scene* s);
// Both sides ready: a source with values, a target with at least one entry whose target exists.
bool rtface_ready(const RtFace* f, const Scene* s);

typedef struct RtfBakeReport {
    int frames;     // frames keyed
    int keys;       // keys made (shape key values, bones' channels)
    int meshes;     // mesh objects that got a new action
    int first, last;
} RtfBakeReport;
// The face keyed over scene frames first..last (step) on `layer` (the layer the body was baked on), named after the
// clip. Each frame the scene is evaluated (a mesh source plays, the body's new keys pose the body) and the face posed.
// Returns the frames keyed (0: nothing; the actions it made are removed).
// new_actions: each face mesh (and the armature when arm_has_action is false and the map moves its bones) gets a new
// action on its base layer first, and the keys go on layer 0.
int rtface_bake(RtFace* f, Scene* s, int first, int last, int step, int layer, bool new_actions, bool arm_has_action, const char* clip,
                RtfBakeReport* rep);

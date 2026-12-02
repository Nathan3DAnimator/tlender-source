// The video mocap put on characters (plan item MC10 of notas-dev/mocap-por-video-plano.md): the ready skeleton
// "Mocap Tlender", the retarget of a take onto any rig through its character definition, the face onto shape keys
// (ARKit or others) and onto real face bones, live straight onto the character, the take kept in the .tlmocap to apply
// again on another character, and the export to the Rivora Engine (.rasset).
//
// THE PIECES
//  - The clip (MrtClip): what the tracking gave, on the take's clock: the body (mocap_skel.h: the hips' place and
//    every MbJoint's local rotation, the livecap.h convention: the identity in the T pose), the feet's contacts, the
//    hands (mocap_hands.h: the hand's frame in the world and the 15 finger bones relative to their parents) and the face
//    (mocap_face.h: the tracked frames, the 478 points in the head's space and the 52 calibrated ARKit values, plus the
//    actor's calibration). Kept in the take as tracks named "mrt_*" (mrt_clip_to_take / mrt_clip_from_take).
//  - The ready skeleton "Mocap Tlender" (mrt_rig_build): a humanoid armature on the clip's own proportions (the actor's
//    profile), bones named as Unity's HumanBodyBones (livecap.h) with fingers, jaw and eyes, its character definition,
//    a mannequin body and a head with the 52 ARKit shape keys. It is also the retarget's source: the clip poses it, and
//    the retarget of AM11 (retarget.h) carries the pose onto the character (proportions, IK of the feet that holds the
//    contacts and of the hands, fingers, offsets).
//  - The face (mocap_retarget_face.c): the character's face found by itself (only morph targets, ARKit-named or not,
//    only face bones, both, or a rig moved by controls), then either a map ARKit value -> shape key / bone channel with
//    a curve per entry (editable), or MC7's solver (mf_solve: the tracked points onto the keys, bones or controls).
//  - The profile (MrtProfile): everything the user tunes for one character (retarget settings, offsets, the face's map
//    and mode), saved per character (<config>/mocap/retarget/<name>.tlmrt).
//
// RESULTS
//  mrt_apply bakes a clip onto a character on a new animation layer (override, weight 1): plain keys, editable; the
//  take stays as it was (apply it again on another character). mrt_live_* poses the character frame by frame (no keys)
//  and can record what came in as a clip.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "livecap_scene.h"
#include "mocap_bench.h"
#include "mocap_face.h"
#include "mocap_hands.h"
#include "mocap_skel.h"
#include "retarget.h"

struct MocapTake;
struct MocapMonoResult;
struct RenderCamera;

#define MRT_RIG_NAME "Mocap Tlender"
#define MRT_PROFILE_EXT ".tlmrt"
#define MRT_MAP_MAX 256
// The character's expressions (the modular face of the Retarget window, 20/11/2026): the 52 named as ARKit's first
// (face_arkit_name order), then the character's own (an ear, a snout, an expression ARKit has not), by index
#define MRT_EXPR_ARKIT 52
#define MRT_EXPR_OWN_MAX 64
#define MRT_EXPR_TOTAL (MRT_EXPR_ARKIT + MRT_EXPR_OWN_MAX)

// --- The clip ----------------------------------------------------------------------------------------------------------
typedef struct MrtClip {
    double fps;                    // the clip's frames (frame i at i / fps on the take's clock)
    int frames;
    // the body
    bool has_body;
    MocapActorProfile profile;     // the actor's bones (the ready skeleton is built on it)
    float* root;                   // frames * 3: the hips' joint (world, meters, Z up, the floor at z = 0)
    float* rot;                    // frames * MBJ_COUNT * 4: MocapSkelFrame.rot (w x y z)
    uint8_t* body_ok;              // frames: 0 = nothing tracked (the frame is taken from its neighbors)
    bool has_contact;
    uint8_t* contact;              // frames * 2: the left and the right foot on the floor
    // the hands (MH_LEFT, MH_RIGHT)
    bool has_hand[2];
    MhHandModel hand_model[2];     // the actor's hands (their rest frames)
    float* hand_rot;               // frames * 2 * 4: the hand's frame in the world (MhPose.rot)
    float* hand_local;             // frames * 2 * MH_BONES * 4: MhHandResult.local
    float* hand_conf;              // frames * 2: 0 = not seen (the body's hand kept, the fingers relaxed toward rest)
    // the face
    bool has_face, has_actor;
    MfActor actor;                 // the actor's calibration (the solver needs its neutral face)
    MfFrame* face;                 // frames (ok = false: nothing tracked)
} MrtClip;

void mrt_clip_init(MrtClip* c, double fps, int frames);
void mrt_clip_free(MrtClip* c);
// Allocates what each part needs (the arrays zeroed, rotations at identity). false without memory.
bool mrt_clip_alloc_body(MrtClip* c);
bool mrt_clip_alloc_hands(MrtClip* c);
bool mrt_clip_alloc_face(MrtClip* c);
// The body from MC5's solver (one result frame per clip frame) and its actor (NULL: the default 1.75 m adult);
// contacts (frames * 2, NULL: none given, the retarget detects them).
bool mrt_clip_set_skel(MrtClip* c, const MocapSkelResult* r, const MocapActorProfile* p, const uint8_t* contacts);
// The body from MC6's one camera solve (rigid_skeleton: MocapMonoResult.rot; the hips from its joints).
bool mrt_clip_set_mono(MrtClip* c, const struct MocapMonoResult* r, const MocapActorProfile* p);
// One hand from MC8 (res[frames], one per clip frame); model NULL: the default hand of the actor's height.
bool mrt_clip_set_hand(MrtClip* c, int hand, const MhHandResult* res, int n, const MhHandModel* model);
// The face from MC7 (frames on the take's clock: mf_frames_to_take) and the actor's calibration.
bool mrt_clip_set_face(MrtClip* c, const MfFrame* fr, int n, const MfActor* actor);
// Frame time -> the pose of a frame between the clip's frames: rotations by slerp, places linear.
void mrt_clip_sample_body(const MrtClip* c, double t, float root[3], float (*rot)[4], bool* ok);

// The clip into the take (tracks "mrt_body", "mrt_contact", "mrt_profile", "mrt_hands", "mrt_hand_model", "mrt_face",
// "mrt_face_pts", "mrt_actor", "arkit52"; replaced when there) and back. take->fps becomes the clip's.
bool mrt_clip_to_take(const MrtClip* c, struct MocapTake* k);
bool mrt_clip_from_take(MrtClip* c, const struct MocapTake* k); // false when the take has no "mrt_*" track

// --- The ready skeleton "Mocap Tlender" ---------------------------------------------------------------------------------
enum { MRT_RIG_FINGERS = 1, MRT_RIG_FACE = 2, MRT_RIG_BODY = 4, MRT_RIG_ALL = 7 };
typedef struct MrtRig {
    int arm;                       // the armature object (-1: none)
    int body, head, eye[2];        // the mesh objects (-1 when not made)
    LiveRig lr;                    // the humanoid bones of the armature (livecap.h's LcBone)
    float height;
} MrtRig;
// Builds it at `at` on an actor's proportions (NULL: 1.75 m) with a hand model (NULL: the default for that height).
// name NULL: MRT_RIG_NAME. false with the reason.
bool mrt_rig_build(Scene* s, const MocapActorProfile* p, const MhHandModel* hand, int flags, vec3 at, const char* name,
                   MrtRig* out, char* err, size_t cap);
// An armature object made by mrt_rig_build (by its bones' names; its meshes found by their parent). false when not.
bool mrt_rig_find(Scene* s, int arm_obj, MrtRig* out);
// The clip's frame f as livecap.h's frame (the body's bones, the fingers turned from the hand's frame to the T pose's,
// the 52 ARKit values); offsets (NULL: none): extra local rotations per MbJoint (degrees, XYZ, armature axes) and a
// place added to the hips.
void mrt_clip_live_frame(const MrtClip* c, double t, const float (*offset_deg)[3], const float* root_offset, LiveFrame* out);
// The ARKit values of the clip at time t (eyes from the gaze when the frame has it), and the jaw and eye bones of the
// ready skeleton turned by them (the head's own shape keys too): `rig` posed. Returns false without a face.
bool mrt_rig_pose_face(Scene* s, const MrtRig* rig, const float arkit[MF_ARKIT]);

// --- The character's face ----------------------------------------------------------------------------------------------
typedef enum MrtFaceKind {
    MRT_FACE_NONE = 0,
    MRT_FACE_ARKIT,     // shape keys named as ARKit's (most of the 52)
    MRT_FACE_KEYS,      // other shape keys (VRM, a sculptor's own names)
    MRT_FACE_BONES,     // real face bones that deform the head, no face keys
    MRT_FACE_MIXED,     // face bones and shape keys
    MRT_FACE_CONTROLS,  // a rig whose face is moved by controls (a faceboard) through drivers / constraints
    MRT_FACE_KIND_COUNT
} MrtFaceKind;
const char* mrt_face_kind_name(int kind); // msgid

typedef struct MrtFaceInfo {
    int kind;                      // MrtFaceKind
    int arm;                       // the armature object (-1: a mesh-only character)
    int meshes[MF_MAX_MESHES], mesh_count; // the meshes of the face (keys and/or deformed under the head)
    char head_bone[TL_BONE_NAME_LEN];
    int arkit_keys;                // of the 52 ARKit names, how many the meshes have (aliases counted)
    int other_keys;                // other shape keys (not the basis)
    int face_bones;                // bones that deform the face under the head (the eyes and the jaw included)
    int controls;                  // faceboard controls (face_gui_build)
    bool jaw, eyes;                // a jaw / both eyes found (role or name)
    char jaw_bone[TL_BONE_NAME_LEN], eye_bone[2][TL_BONE_NAME_LEN]; // [0] the left eye (+X), [1] the right
    bool arp;                      // Auto-Rig Pro's face controls (c_jawbone.x, c_eyelid_top.l...): the ARKit values go
                                   // onto them by a map of its own (mrt_face_auto_map), not by the point solver
    float head_len;                // the head bone's length (the map's moves scale with it)
    bool tongue;                   // tongue bones ("tongue", "tong_01", "lingua"...): tongueOut moves the chain's root
    char tongue_bone[TL_BONE_NAME_LEN];
    float tongue_len;              // the chain's length (armature units)
    // Eyelid bones (not Auto-Rig Pro's controls): [side: 0 left (+X), 1 right][0 upper, 1 lower]; "" when missing.
    // lid_close: the turn about the armature's X (degrees) that closes it, measured from the rig (the lids meet a
    // little below the middle; one lid alone covers the eye)
    bool lids;
    char lid_bone[2][2][TL_BONE_NAME_LEN];
    float lid_close[2][2];
    int fx_keys;                   // shape keys that are not expressions (iris, pupil, cornea): out of the kind's count
} MrtFaceInfo;
// Looks at a character (an armature object, or a mesh object: then its armature, if it is skinned to one): its meshes,
// their shape keys, the face bones and controls. false when there is no character there.
bool mrt_face_detect(Scene* s, int object, MrtFaceInfo* out);
void mrt_face_summary(const MrtFaceInfo* fi, char* out, size_t cap); // "Rosto: misto (18 ossos, 5 shape keys)"

// How the face is applied
enum { MRT_FMODE_AUTO = 0, MRT_FMODE_MAP, MRT_FMODE_SOLVE, MRT_FMODE_OFF, MRT_FMODE_COUNT };
// A map entry's target. The first three move the character (src: the character's expression). The modular face adds
// two kinds of records to the same list (so a profile keeps them in its "map" lines):
//  - MRT_FT_EXPR: one of the character's own expressions: src its index (MRT_EXPR_ARKIT + k), target "group/name"
//    (no group: "name"), on;
//  - MRT_FT_ROUTE: what feeds a character's expression from the source (many to many): src the character's expression,
//    target the source's ARKit name, amount the weight at the source's 1, from the value at its 0, curve, on. A built-in
//    expression without any route takes the source's value of its own name (ARKit's jawOpen feeds jawOpen); with routes,
//    only them. Each expression's value is the sum of its routes, 0..1.
enum { MRT_FT_KEY = 0, MRT_FT_BONE_ROT, MRT_FT_BONE_LOC, MRT_FT_EXPR, MRT_FT_ROUTE, MRT_FT_COUNT };
typedef struct MrtMapEntry {
    int src;                       // the character's expression (0..MRT_EXPR_TOTAL-1: ARKit's order, then its own)
    int kind;                      // MRT_FT_*
    char target[64];               // the shape key or the bone
    int axis;                      // bones: the armature axis turned about / moved along (0 X, 1 Y, 2 Z)
    float amount;                  // at the value 1: the key's value, degrees, or meters
    float curve[5];                // the response at 0, .25, .5, .75 and 1 (linear between; the identity by default)
    bool on;
    // The Retarget window's face (onda RG 3): "from how much to how much" (the target's value at the expression's 0;
    // amount stays the one at 1), the bone's own axes instead of the armature's, and whether the user (or an exact
    // ARKit name) confirmed it: an entry not sure is a suggestion (yellow in the window)
    float from;
    bool local;
    bool sure;
} MrtMapEntry;
// An entry that moves the character (a shape key or a bone), not an expression nor a route
static inline bool mrt_entry_moves(const MrtMapEntry* e) { return e->kind >= MRT_FT_KEY && e->kind <= MRT_FT_BONE_LOC; }
// The curve of an entry at value v (0..1): curve linear between its 5 points.
float mrt_curve_eval(const float curve[5], float v);
// What an entry gives its target at the expression's value v (0..1): from + curve(v) * (amount - from).
float mrt_entry_eval(const MrtMapEntry* e, float v);
void mrt_curve_identity(float curve[5]);

// --- The profile (per character) ------------------------------------------------------------------------------------
typedef struct MrtProfile {
    char character[64];            // the character's name (the file's)
    bool body, hands, face;        // what is applied (all on)
    RetargetParams params;         // retarget.h (IK of the feet, the hands' mode, contacts...)
    float offset_deg[MBJ_COUNT][3];// a local rotation added to each joint of the source (degrees; arms out, a straighter spine)
    float root_offset[3];          // meters, added to the hips (in the source's space)
    float hip_scale;               // 0: the ratio of the hips' heights (retarget.h); else the scale of the hips' motion
    bool rig_to_fk;                // a control rig's limbs in IK switched to FK first (retarget_bake's rig_to_fk; on):
                                   // the mocap is FK by nature, and the rig's IK pole twisted the shins
    int face_mode;                 // MRT_FMODE_*
    float face_gain;               // every face value times this (1)
    float face_smooth;             // 0..1: the face's values smoothed in time (0)
    int map_count;
    MrtMapEntry map[MRT_MAP_MAX];
    MfSolveOptions solve;          // MRT_FMODE_SOLVE
    float bone_gain;               // the solver's face bones' channels times this (1)
} MrtProfile;
void mrt_profile_default(MrtProfile* p);
// The file of a character's profile: <config>/mocap/retarget/<name>.tlmrt (the folder made). false without a folder.
bool mrt_profile_path(const char* character, char* out, size_t cap);
bool mrt_profile_save(const MrtProfile* p, const char* path, char* err, size_t cap);
bool mrt_profile_load(MrtProfile* p, const char* path, char* err, size_t cap);
// One entry of the face's map as a profile's "map ..." line (with its '\n') and back (the Retarget window's profiles
// keep their face map in the same lines). false when the line is not one.
void mrt_map_write_line(FILE* f, const MrtMapEntry* e);
bool mrt_map_parse_line(const char* line, MrtMapEntry* e);
// The character's saved profile (by its object's name), else the default with its face's map made (mrt_face_auto_map).
void mrt_profile_for(Scene* s, int object, MrtProfile* p);
// The face's default map for a character: each ARKit value onto its key by name (and the known aliases: VRM, CC, the
// "_L / Left" variants), the visemes and the common names of other rigs, Portuguese names (mrt_face_pt_of_name), the
// jaw's and the eyes' bones by turns; the keys a driver moves from a bone go by that bone (mrt_face_keys_to_drives).
// Returns the entries made: the built-in expressions' entries replaced; the character's own expressions, their entries
// and the routes stay.
int mrt_face_auto_map(Scene* s, const MrtFaceInfo* fi, MrtProfile* p);
// The ARKit values the character has no part for, onto the parts it has (a jaw without lips: mouthClose closes the
// jaw back; no inner brow: the outer ones lift). Suggestions; called by the automatic map and the preset. Returns how
// many entries were added.
int mrt_face_fill_missing(MrtProfile* p);
// The ARKit value a shape key's name is (any case and spacing, the "_L" / "L" / "Left" sides; aliases not): -1.
int mrt_face_arkit_of_name(const char* name);
// The mode MRT_FMODE_AUTO picks for a face: the map for ARKit keys or a few bones (jaw, eyes), the solver otherwise
// (when the clip has the points; else the map).
int mrt_face_mode_for(const MrtFaceInfo* fi, bool has_points);
// The character's expressions from the source's 52 ARKit values (0..1): each the sum of its routes (MRT_FT_ROUTE), or,
// a built-in one without routes, the value of its own name. out[MRT_EXPR_TOTAL], each 0..1.
void mrt_expr_values(const MrtProfile* p, const float* arkit, float* out);
// A shape key name read in Portuguese (and the studio characters' names: Sorrindo, BocaAbre, OlhoFecha.L, SobranCima...):
// up to cap ARKit values with weights (an unsided name takes both sides at half). Returns how many (0: not understood).
int mrt_face_pt_of_name(const char* name, int* arkit, float* weight, int cap);

// A shape key moved by a driver from a bone (a slider of a face panel beside the head, with Limit Location): the
// driver read backwards. The bone's channel that gives the key its 1 (from its rest), and the curve that keeps the key
// linear in the expression. Keying the slider is what moves the key (the driver writes over a keyed shape key).
typedef struct MrtKeyDrive {
    char bone[TL_BONE_NAME_LEN];
    int kind;                      // MRT_FT_BONE_LOC (meters) or MRT_FT_BONE_ROT (degrees)
    int axis;                      // 0..2
    bool local;                    // the bone's own axes (its channels, the driver's Local / Transform space)
    float amount;                  // the channel's move from its rest that gives the key its top (1, or as far as it goes)
    float curve[5];                // the move's fraction for the key at 0, .25, .5, .75, 1 of the way
    float rest_value, top_value;   // the key's value at the slider's rest and at `amount`
    int driver;                    // Scene.rig.drivers
} MrtKeyDrive;
// The drive of a shape key of the face (its first mesh that has a driver on it). false when nothing moves it from a
// bone of the face's armature.
bool mrt_face_key_drive(Scene* s, const MrtFaceInfo* fi, const char* key, MrtKeyDrive* out);
// The map's shape key entries whose keys are driven by a bone become that bone's channel (an entry at weight w: w times
// the move; two entries of one expression on the same channel are one). Returns the entries changed.
int mrt_face_keys_to_drives(Scene* s, const MrtFaceInfo* fi, MrtProfile* p);

// Ready maps (presets) of the ARKit values onto shape keys of known names: 0 the studio characters' Portuguese keys
// (Sorrindo, Bochecha, BocaAbre, DenteAbre, BocaTriste, BocaSurpreso, OlhoFecha(.L/.R), OlhoFeliz, OlhoTriste,
// SobranCima(.L/.R), SobranBaixo, SobranLado). The built-in expressions' entries are replaced (the character's own
// expressions and the routes stay); the keys a driver moves go by their bones. Returns the entries made.
int mrt_face_preset_count(void);
const char* mrt_face_preset_name(int preset); // msgid
int mrt_face_preset_map(Scene* s, const MrtFaceInfo* fi, MrtProfile* p, int preset);

// --- The face on a character ----------------------------------------------------------------------------------------
typedef struct MrtFace MrtFace;
// The face applier of a detected face with a profile (the map / the solver). NULL with err.
MrtFace* mrt_face_new(Scene* s, const MrtFaceInfo* fi, const MrtProfile* p, char* err, size_t cap);
void mrt_face_free(MrtFace* f);
int mrt_face_mode(const MrtFace* f); // the mode it runs (AUTO resolved)
MfChar* mrt_face_char(MrtFace* f);   // MC7's character (the solver's), NULL in map mode
// Binding the tracked points to the character (the solver needs it):
//  - by a render of the face at rest seen by the face network (the best: MC7's mf_char_bind_rays), lm in pixels;
//  - or by the actor's neutral face placed on the character's eyes (no network: the eyes' bones or meshes give the
//    place and the size, the points cast onto the face from the front).
int mrt_face_bind_render(MrtFace* f, const struct RenderCamera* cam, const float (*lm)[3], const bool* use);
int mrt_face_bind_actor(MrtFace* f, const MfActor* actor);
// The actor's calibration against the character (after binding).
bool mrt_face_set_actor(MrtFace* f, const MfActor* actor);
// One frame onto the character (the scene's keys, bones and controls set, no animation keys). The head bone is left as
// the body put it. cam_to_world: the tracked camera (NULL: the origin; only the solver uses it).
bool mrt_face_frame(MrtFace* f, const MfFrame* fr, const float* cam_to_world);
// Map mode: the character's expressions given straight (MRT_EXPR_TOTAL values, the routes skipped: a test of one).
bool mrt_face_frame_expr(MrtFace* f, const float* expr);
// Keys what the face drives at a frame on a layer (shape key values, face bones, controls). Returns the keys made.
int mrt_face_key(MrtFace* f, float frame, int layer);
// The last frame's values: the character's keys (names, values) and bones, for the tests and the preview.
int mrt_face_values(const MrtFace* f, const char** names, float* values, int cap);
float mrt_face_rms_mm(const MrtFace* f); // the solver's fit of the last frame (0 in map mode)

// --- Applying a clip onto a character -----------------------------------------------------------------------------
typedef struct MrtApplyArgs {
    int character;                 // an armature object with a character definition (made by the analyzer when
                                   // missing), or a mesh object for a face alone
    int frame_start;               // the scene frame of the clip's time 0
    const char* layer_name;        // the new layer's name (NULL: "Mocap")
    const MrtProfile* profile;     // NULL: mrt_profile_for
    int source_rig;                // a ready skeleton to use as the source (-1: one is made, hidden, and kept)
    bool keep_source;              // leave the source's keys (its own layer) for a look (off: the source is removed)
} MrtApplyArgs;
typedef struct MrtReport {
    int frames;                    // scene frames keyed
    int layer;                     // the new layer
    int source_rig;                // the source armature (-1 when removed)
    RetargetReport rt;             // the body's retarget
    int face_kind, face_mode;
    int face_keys;                 // keys on the face (shape keys, bones, controls)
    float face_rms_mm;             // the solver's mean fit (MRT_FMODE_SOLVE)
    double ms_body, ms_face;       // per frame
    char error[160];
} MrtReport;
// The clip onto the character over scene frames frame_start.. (the scene's end grows to hold it), keyed on a new
// layer (override). Returns the frames; 0 with rep->error.
int mrt_apply(Scene* s, const MrtClip* c, const MrtApplyArgs* a, MrtReport* rep);

// --- Live ---------------------------------------------------------------------------------------------------------------
typedef struct MrtLive MrtLive;
// A character posed live (webcam, phone: mocap_mono_live_* / mocap_skel_live_* / mf_track / the hands' tracker): the
// ready skeleton (made hidden on the actor's profile) bound to the character. actor_face: the face's calibration (NULL:
// the face waits for mrt_live_set_actor). NULL with err.
MrtLive* mrt_live_new(Scene* s, int character, const MrtProfile* p, const MocapActorProfile* actor,
                      const MfActor* actor_face, char* err, size_t cap);
void mrt_live_free(MrtLive* l);          // the hidden source removed from the scene
bool mrt_live_set_actor(MrtLive* l, const MfActor* actor_face);
// One frame (each part NULL when it did not come): the body (root, MBJ_COUNT rotations), the hands, the face. The
// character is posed (scene evaluated). dt: seconds since the last frame (the contacts). false when nothing was posed.
bool mrt_live_push(MrtLive* l, double t, const float* root, const float (*rot)[4], const MhHandResult* hands[2],
                   const MfFrame* face, float dt);
// Recording: every pushed frame kept (resampled at fps on stop) as a clip.
void mrt_live_record(MrtLive* l, bool on, double fps);
bool mrt_live_take_clip(MrtLive* l, MrtClip* out); // the recording (out initialized here); false when empty
void mrt_live_stats(const MrtLive* l, double* ms_per_frame, int* frames);

// --- The Rivora Engine ----------------------------------------------------------------------------------------------------
// The character (its armature, its meshes, the morph targets and their weights) with the frames of its animation,
// written as a .rasset (io_rasset.h; the shape keys as the MRPH / MWGT blocks). frame_end < frame_start: the scene's.
bool mrt_export_rasset(Scene* s, int character, int frame_start, int frame_end, const char* path, char* err, size_t cap);

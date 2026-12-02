// The Mocap tab's thin interface with the cleanup (MC9) and the application onto a character (MC10), items of
// notas-dev/mocap-por-video-plano.md. MC9 and MC10 were made at the same time as the tab (MC11), in other branches:
// the tab calls only what is declared here, and mocap_wizard_ext.c implements it with what already existed (the
// skeleton solver of MC5 for the cleanup, the live capture's bake and the retarget of AM11 for the application). At
// the merge each function's body is replaced by the call to MC9's / MC10's own (notas-dev/onda-mocap-3/mc11.md says
// which); the types here stay the tab's.
#ifndef TLENDER_MOCAP_WIZARD_EXT_H
#define TLENDER_MOCAP_WIZARD_EXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_bench.h"   // MbJoint, MBJ_COUNT
#include "mocap_face.h"    // MfFrame, MfActor
#include "mocap_hands.h"   // MhPose
#include "mocap_skel.h"    // MocapActorProfile

// The body over the take: a uniform grid of frames (frame i at take seconds t0 + i / rate). Rotations as
// mocap_skel.h's MocapSkelFrame.rot (w x y z; the hips' in the world, the others local to the parent, the identity at
// rest: livecap.h's convention, straight into a LiveFrame).
typedef struct MwMotion {
    int frames;
    double t0, rate;
    float* joints;      // frames * MBJ_COUNT * 3 (meters, world Z up, the floor at z = 0)
    float* conf;        // frames * MBJ_COUNT (0..1: how sure the tracking was)
    float* rot;         // frames * MBJ_COUNT * 4
    uint8_t* contact;   // frames * 2: the left and the right foot on the floor
    MhPose* hands;      // frames * 2 (left, right) or NULL: the fingers (mocap_hands.h), valid where hand_ok
    uint8_t* hand_ok;   // frames * 2
    float* hand_local;  // frames * 2 * MH_BONES * 4: each finger bone relative to its parent (MhHandResult.local)
    MocapActorProfile profile;
} MwMotion;
void mw_motion_free(MwMotion* m);
bool mw_motion_alloc(MwMotion* m, int frames, double t0, double rate, bool hands);
bool mw_motion_copy(MwMotion* dst, const MwMotion* src); // deep; dst empty or freed
// The pose at a take time (linear between frames; rotations by nlerp): joints MBJ_COUNT * 3, rot MBJ_COUNT * 4 (either
// may be NULL). False outside the motion or when it is empty.
bool mw_motion_at(const MwMotion* m, double t, float* joints, float* rot);

// The face over the take (the same kind of grid): the 52 ARKit values (face_arkit_name order) and the head.
typedef struct MwFace {
    int frames;
    double t0, rate;
    float* arkit;       // frames * 52 (0..1, calibrated)
    float* head;        // frames * 4: the head's rotation in its camera (w x y z)
    uint8_t* ok;        // frames: tracked
    int source;         // the take's source it came from
    MfFrame* fr;        // frames: MC7's whole frames on this grid (the points too: MC10's solver onto the character)
    MfActor* actor;     // the actor's calibration the tracker used (NULL: none)
} MwFace;
void mw_face_free(MwFace* f);
bool mw_face_alloc(MwFace* f, int frames, double t0, double rate);
bool mw_face_copy(MwFace* dst, const MwFace* src);

// --- Limpar (MC9) --------------------------------------------------------------------------------------------------
typedef struct MwxCleanOptions {
    float smooth;        // 0..1: how much to smooth (0: nothing)
    bool keep_impacts;   // a filter that keeps the hits (no blurred punches)
    bool lock_feet;      // the feet held on the floor while in contact
    bool lock_hands;     // the hands held while still on something (a table, a wall)
    bool physics;        // light physics: balance, nothing goes through the floor
} MwxCleanOptions;
void mwx_clean_defaults(MwxCleanOptions* o);
// Cleans the motion into out (out empty or freed; it gets the whole motion). t0 < t1: only that span is redone (the
// rest is copied as it was); t1 <= t0: everything. False with err.
bool mwx_clean(const MwMotion* in, const MwxCleanOptions* o, double t0, double t1, MwMotion* out, char* err, size_t cap);
// "Corrigir um trecho": the span replaced by what its two ends give (MWX_FIX_BRIDGE: a smooth bridge over a bad
// moment) or smoothed hard (MWX_FIX_SMOOTH). In place.
enum { MWX_FIX_BRIDGE = 0, MWX_FIX_SMOOTH = 1 };
bool mwx_fix_span(MwMotion* m, double t0, double t1, int how);
// Who does the cleanup ("MC11 (provisório)" until MC9 is merged).
const char* mwx_clean_backend(void);

// --- Aplicar (MC10) ------------------------------------------------------------------------------------------------
struct Scene;
enum {
    MWX_TARGET_NEW_SKELETON = 0, // the ready skeleton "Mocap Tlender" (made in the scene)
    MWX_TARGET_CHARACTER,        // an armature of the scene with a character definition (the retarget)
    MWX_TARGET_FACE_KEYS,        // a mesh with shape keys (ARKit names, or others through the map)
    MWX_TARGET_FACE_BONES,       // a character whose face has bones (and maybe keys and controls)
};
typedef struct MwxTarget {
    int kind;            // MWX_TARGET_*
    int object;          // the scene's object (-1 for the new skeleton)
    char name[64];
    char detail[160];    // "52 shape keys", "definição de personagem: 22 papéis"...
} MwxTarget;
// The body's destinations: the new skeleton first, then the scene's characters: the armatures with a character
// definition and the ones the analyzer finds human (a rig just opened: its definition is made when applied). Returns
// how many.
int mwx_targets(struct Scene* s, MwxTarget* out, int cap);
// The character definition of an armature that has none (as Pose > Preparar personagem: the analyzer's roles, the human
// limits and masses). True when it has one now.
bool mwx_prepare_character(struct Scene* s, int object);
// The face's destinations: meshes with shape keys and characters with face bones. Returns how many.
int mwx_face_targets(struct Scene* s, MwxTarget* out, int cap);

typedef struct MwxApplyOptions {
    int body_target;     // index into mwx_targets' list (-1: no body)
    int face_target;     // index into mwx_face_targets' list (-1: no face)
    int frame_start;     // the scene frame of take time t0
    bool fingers;        // the hands' fingers too (when the motion has them)
    char layer_name[64]; // the new animation layer ("" : "Mocap <take>")
    // For the animator's polish: an empty additive layer "Ajustes" above the mocap's (active: the keys made by hand go
    // there, the mocap stays under them; the mocap's layer stays editable too).
    bool polish_layer;
    // The mocap's layer with keys only where the motion needs them (each bone its own key frames), not on every frame:
    // easier to edit.
    bool reduce_keys;
} MwxApplyOptions;
typedef struct MwxApplyReport {
    int frames;          // scene frames keyed
    int body_keys, face_keys;
    int skeleton_object; // the "Mocap Tlender" skeleton made or used (-1)
    int layer;           // the animation layer the keys went to (-1)
    int polish_layer;    // the empty layer above it for the animator's changes (-1)
    int key_frames, key_frames_before; // the mocap layer's keys after / before reduce_keys (0: not reduced)
    char message[256];
} MwxApplyReport;
// Bakes the body and/or the face into keys on a new animation layer (the take stays as it was: apply it again to
// another character). The lists are taken again from the scene (indices as mwx_targets / mwx_face_targets give now).
bool mwx_apply(struct Scene* s, const MwMotion* body, const MwFace* face, const MwxApplyOptions* o, MwxApplyReport* rep,
               char* err, size_t cap);
const char* mwx_apply_backend(void);

#endif

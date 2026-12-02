// The mocap's skeleton solver (plan item MC5 of notas-dev/mocap-por-video-plano.md; MC6 uses it too): 3D joints that
// come noisy, with holes and with bones that stretch (triangulated from several cameras, or lifted from one) become a
// skeleton with fixed bone lengths, joints within their limits and a smooth motion without lag.
//
// THE SKELETON
//   The bench's joints (mocap_bench.h, MbJoint: the heads of the humanoid bones named as Unity names them, plus the ends
//   of the head, the hands and the toes). Each joint but the hips hangs from its parent by a fixed offset given in the
//   parent's frame at rest; the rest pose is the T pose in Tlender's axes (the actor's left at +X, its front at -Y, Z
//   up, meters), with every rest orientation the identity: livecap.h's convention, so a result goes straight into a
//   LiveFrame / the retarget of AM11 (a bone's local rotation = rot[j] of its head joint j).
//   Kinematics: head[j] = head[parent] + G[parent] * offset[j]; G[j] = G[parent] * rot[j]; G[hips] = rot[hips].
//   The tips (HeadTop, *HandTip, *ToeTip) are ends: their rot stays the identity.
//
// THE ACTOR'S PROFILE
//   The bone lengths of one actor, measured once (mocap_skel_profile_measure: the median length of each bone over the
//   frames where both ends are confident, the left and the right side averaged; what cannot be measured, as the spine's
//   pieces between the hips and the neck, is the template's proportions scaled to what was measured), and the height.
//   A profile is kept and reused for the next takes of the same actor.
//
// THE FIT (mocap_skel_fit)
//   Per frame a Gauss-Newton over the hips' place and every bone's rotation: the skeleton's joints against the given
//   ones weighted by their confidence (a joint with confidence 0 is free: the hips, the spine, the clavicles are placed
//   by the rest), plus soft limits (the knee and the elbow are hinges that do not bend backwards, the spine pieces
//   share the bend, the clavicles and the toes move little, nothing goes under the floor), started from the frame
//   before. Offline (the whole take at once) the joints and the result are smoothed by a local quadratic fit centered
//   on each frame (zero phase: no lag, peaks kept); live (frame by frame, mocap_skel_live_*) by an adaptive filter (One
//   Euro: smooth when still, little lag when fast).
//
// Pure: no Scene, no UI; compiles on the PC and on Android.
#ifndef TLENDER_MOCAP_SKEL_H
#define TLENDER_MOCAP_SKEL_H

#include <stdbool.h>
#include <stddef.h>

#include "mocap_bench.h" // MbJoint, MBJ_COUNT (only the enum)

typedef struct MocapActorProfile {
    float height;                 // meters, the floor to the top of the head standing straight (0: unknown)
    float offset[MBJ_COUNT][3];   // each joint's rest offset from its parent, in the parent's rest frame; [MBJ_HIPS] =
                                  // the hips' rest place (x 0, y 0, z its height above the floor)
    bool measured[MBJ_COUNT];     // the bone's length came from the actor (else from the template)
    int frames_used;              // frames that measured something
} MocapActorProfile;

// The template's proportions (an adult of height `height`, 1.75 when 0).
void mocap_skel_profile_default(MocapActorProfile* p, float height);
// Measures an actor from 3D joints: frames * MBJ_COUNT * 3 floats (meters, world) and their confidence (frames *
// MBJ_COUNT, 0..1; NULL: all 1). The lengths come from the frames where both ends of a bone are confident (>= 0.5);
// the directions stay the template's (a symmetric T pose). height: the actor's (0: estimated from the measured bones).
// false when too little could be measured (fewer than 10 frames with the legs and the arms).
bool mocap_skel_profile_measure(MocapActorProfile* p, const float* joints, const float* conf, int frames, float height);
// The bone length of joint j (|offset[j]|).
float mocap_skel_bone_length(const MocapActorProfile* p, int j);
// The parent of each joint (-1 for the hips) and whether it is a tip (no rotation of its own).
int mocap_skel_parent(int j);
bool mocap_skel_is_tip(int j);

typedef struct MocapSkelSettings {
    float rate;          // frames per second of the input (needed for the smoothing and the live filter; 0: 60)
    bool smooth;         // smoothing on (on)
    float smooth_ms;     // offline: the half width of the local fit (60 ms); live: the One Euro filter's min cutoff
                         // is 1000 / (2 pi smooth_ms) Hz
    bool limits;         // the joint limits (on)
    float floor_z;       // the floor's height; joints are kept above it when use_floor
    bool use_floor;
    int iterations;      // Gauss-Newton steps per frame (0: 8)
    float min_conf;      // joints below this confidence are free (0.05)
} MocapSkelSettings;
void mocap_skel_settings_default(MocapSkelSettings* s, float rate);

typedef struct MocapSkelFrame {
    float root[3];              // the hips' joint (world)
    float rot[MBJ_COUNT][4];    // w x y z: rot[MBJ_HIPS] is the hips' rotation in the world, the others local to their
                                // parent (the identity at rest and for the tips)
    float joints[MBJ_COUNT * 3];// the skeleton's joints (world)
    float error;                // the mean distance (m) of the confident given joints to the skeleton's
    int used;                   // given joints used
} MocapSkelFrame;

typedef struct MocapSkelResult {
    int frames;
    MocapSkelFrame* f;          // frames
    float mean_error;           // over the frames (m)
    double seconds;             // the time the fit took
} MocapSkelResult;

// The forward kinematics: root and rot as in MocapSkelFrame into joints (MBJ_COUNT * 3).
void mocap_skel_fk(const MocapActorProfile* p, const float root[3], const float (*rot)[4], float* joints);

// Fits the whole take (offline): joints3d frames * MBJ_COUNT * 3 (meters, world), conf frames * MBJ_COUNT (0..1;
// NULL: all 1; a joint the source does not give has 0). settings NULL: the defaults at 60 frames per second. The result
// (freed by mocap_skel_result_free) has one frame per input frame. false without memory or frames.
bool mocap_skel_fit(const MocapActorProfile* p, const float* joints3d, const float* conf, int frames,
                    const MocapSkelSettings* settings, MocapSkelResult* out);
void mocap_skel_result_free(MocapSkelResult* r);

// Live: frame by frame (causal), the same fit with the One Euro filter before and after.
typedef struct MocapSkelLive MocapSkelLive;
MocapSkelLive* mocap_skel_live_new(const MocapActorProfile* p, const MocapSkelSettings* settings); // NULL without memory
void mocap_skel_live_free(MocapSkelLive* l);
void mocap_skel_live_reset(MocapSkelLive* l);
// One frame: joints MBJ_COUNT * 3, conf MBJ_COUNT (NULL: all 1). false when nothing could be fitted (the last pose kept).
bool mocap_skel_live_step(MocapSkelLive* l, const float* joints, const float* conf, MocapSkelFrame* out);

#endif

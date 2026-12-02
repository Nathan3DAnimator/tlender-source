// The mocap's cleanup (plan item MC9 of notas-dev/mocap-por-video-plano.md, merge note notas-dev/onda-mocap-3/mc9.md):
// what the skeleton solver (mocap_skel.h, MC5/MC6) gives becomes a take ready to apply, and the Mocap tab (MC11) shows
// where it is good and lets the user fix a span.
//
// THE PIECES (each usable alone; mocap_clean_from_joints does them all: 0, the skeleton's fit, then mocap_clean_run's
// 1-4 in order)
// 0. Before the skeleton's fit (mocap_clean_joints, in place of mocap_skel's own smoothing): each joint's place smoothed
//    the way 1 smooths the skeleton, robustly (a glitch frame, a flipped point, loses its weight) and the short holes
//    filled. Smoothing the places before the fit beats smoothing the fitted rotations after it: a noisy fit has glitches
//    (a foot or a hand that flips for a frame) no smoothing of rotations undoes.
// 1. A filter that keeps impacts: the skeleton's root and bone rotations smoothed by a local quadratic fit centered on
//    each frame (zero phase: no lag), robust, but not over an impact. An impact is a sudden change of an end's velocity
//    (a punch that stops on the target, a foot that strikes the floor, a landing): found per end (hands, feet, head,
//    hips) where a kink (two lines meeting) explains the frames around clearly better than a parabola and the change
//    of speed stands above the take's noise; around it the bones of that limb follow a model with one place and a
//    parabola on each side (the place from both sides, the speeds from each side alone), so the peak speed and the
//    stop stay sharp.
// 2. Contacts held: a foot (or a hand) in contact keeps its contact point still (in the world, or on the body part it
//    touches), by a two bone IK of the limb (hip-knee-ankle, shoulder-elbow-wrist) that keeps the end's own rotation.
//    The correction is exact inside the contact and eases in before it and out after it (never inside: fading inside
//    a contact makes the foot skate), by a cubic Hermite that leaves the contact with the correction's own slope
//    (monotone: never past its ends) over 150 ms (RGBMocap's contact_offsets; its length by the correction's size,
//    lock_blend_speed, and a new anchor where the foot walks inside one contact, anchor_split_m, are there, off:
//    measured neutral). Contacts come from MC6 (MocapMonoResult.contact), from the hands of MC8
//    (mocap_clean_hand_contacts) or, for the feet, are found here (low and still); a jump (an arc of both feet that
//    rises 15 cm and comes down) is never a contact, and no transition reaches into it.
// 3. Light physics (a driven simulation of the balance, off with physics = false): the center of mass from the
//    segments' masses kept over the base of support (the convex hull of the feet in contact) by shifting the hips along
//    the floor (smoothly, at most balance_max), the feet kept where they stand, only while the body stands (about
//    still for 0.4 s: a walk or a run is balanced by its steps, and its own dynamics are trusted; there the ZMP and the
//    CoM agree); the root's height by one smoothing spline that puts the standing feet on the floor (weight 1 standing,
//    0.02 in the air, a jump's own arc kept: RGBMocap's root target); and nothing under the floor (the feet raised by
//    their IK, the body by the hips).
// 4. The forward kinematics again: the result is a valid skeleton (same bone lengths, MocapSkelFrame).
// 5. Quality per span (mocap_quality_*): from the joints' confidences (and, when given, which ones were out of the
//    frame or hidden, the image's sharpness, the solver's error) a score per frame, then spans green / yellow / red
//    with the reason (occlusion, out of frame, low confidence, blurred).
// 6. Redo a span (mocap_clean_redo / _bridge / _splice): only frames [a, b] computed again (refit with other settings,
//    or bridged from the frames around it), blended into the take at both ends so the edges stay continuous.
// 7. A correction layer (McLayer): keys on top of the take (a bone's rotation, the root's place) evaluated as deltas,
//    interpolated between keys and fading out around them; the take underneath is never changed. It can be kept in
//    the .tlmocap as a track (mocap_layer_to_take / _from_take).
//
// Pure: no Scene, no UI; compiles on the PC and on Android.
#ifndef TLENDER_MOCAP_CLEAN_H
#define TLENDER_MOCAP_CLEAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_skel.h" // MocapActorProfile, MocapSkelFrame, MbJoint

// The limbs that can be held in contact
enum { MCL_L_FOOT = 0, MCL_R_FOOT, MCL_L_HAND, MCL_R_HAND, MCL_LIMBS };
// How the feet's contacts are found (MocapCleanSettings.detect_gate)
enum { MCD_LOW_STILL = 0, MCD_GEOMETRY, MCD_BOTH };
// The slope of a hold's transition at the contact's edge (MocapCleanSettings.lock_blend_slope)
enum { MCB_FLAT = 0, MCB_SLOPE, MCB_MONOTONE };

typedef struct MocapCleanSettings {
    // 1. the filter
    bool filter;             // on
    float smooth_ms;         // the joints' smoothing before the fit (mocap_clean_joints): the local fit's half width (60 ms)
    float rot_smooth_ms;     // the skeleton's (root and rotations) in mocap_clean_run (35 ms)
    bool keep_impacts;       // the impacts found are not smoothed over (on)
    float impact_min_speed;  // an impact changes an end's speed by at least this (m/s, 1.5)
    float impact_sigma;      // and by this many times the noise of that change (4)
    float min_noise_mm;      // a take quieter than this (mocap_clean_noise) is already smooth: not smoothed again (2 mm)
    // 2. the contacts
    bool lock_feet, lock_hands; // on, on
    bool detect_feet;        // the feet's contacts found here when the input has none (on)
    int detect_gate;         // how the feet's contacts are found: MCD_LOW_STILL (MC9's: the ball low and still), MCD_GEOMETRY
                             // (RGBMocap's gate: the sole slower than 0.7 m/s on the floor and 0.8 m/s vertically, within
                             // 12 cm of the lower foot, 60 ms at least) or MCD_BOTH (both must agree)
    bool keep_jumps;         // a flight (both feet in an arc that rises >= 15 cm and comes down) never becomes a contact (on)
    float lock_blend_ms;     // the shortest transition into and out of a hold (150 ms); the transition lasts as long as the
                             // correction takes at lock_blend_speed, between this and lock_blend_max_ms, always outside the
                             // contact (the hold is exact inside it), a cubic Hermite with the speed continuous at both ends
    float lock_blend_max_ms; // the longest transition (500 ms)
    float lock_blend_speed;  // the correction's speed that sets the transition's length (RGBMocap's 0.8 m/s; 0, the
                             // default: always lock_blend_ms; measured neutral)
    int lock_blend_slope;    // the transition's slope at the contact's edge: MCB_FLAT (none: smoothstep's ease), MCB_SLOPE
                             // (the correction's own: the limb's speed continuous) or MCB_MONOTONE (that slope where it
                             // heads toward the release, limited so the curve never passes its ends: Fritsch-Carlson)
    float anchor_split_m;    // a foot that walks farther than this inside one contact gets a new anchor there, the handoff
                             // smoothed over 0.2 s (RGBMocap's 0.12 m; 0, the default: one anchor per contact; neutral)
    bool root_spline;        // the root's height by a smoothing spline (weight 1 while a foot stands, 0.02 in the air) that
                             // puts the standing feet on the floor, instead of per frame pushes (on)
    float root_dead_m;       // the spline leaves this much of a standing foot's height off the floor alone (m, 0.01): a take
                             // whose feet already stand is not moved by their few mm of noise
    bool floor_from_feet;    // the floor the standing feet are put on is the 5th percentile of their heights (RGBMocap)
                             // instead of floor_z (off: floor_z is known here)
    float lock_max;          // a contact that would move its point more than this is not held (m; 0: always, the default)
    float min_contact_ms;    // shorter contacts are ignored (100 ms)
    // 3. the light physics
    bool physics;            // on: balance and floor below (both off when false)
    bool balance;            // the center of mass over the feet in contact while standing (on)
    float balance_tolerance; // a CoM this far outside the support is left alone (m, 0.02)
    float balance_max;       // the largest shift of the hips (m, 0.10)
    bool floor;              // nothing under the floor (on)
} MocapCleanSettings;
void mocap_clean_settings_default(MocapCleanSettings* s);
// Changes settings from "name=value" words (to study them: TLENDER_CLEAN_OPTS in the tests and the Mocap tab): smooth rot
// impacts sigma speed physics balance feet filter lockmax blend blendmax blendspeed slope gate jumps split spline dead floorfeet.
// NULL or empty: nothing changes.
void mocap_clean_settings_parse(MocapCleanSettings* s, const char* words);

typedef struct MocapCleanInput {
    const MocapActorProfile* profile;
    int frames;
    float rate;                  // frames per second (0: 60)
    const MocapSkelFrame* f;     // frames (root and rot are used; joints are recomputed)
    const float* conf;           // NULL or frames * MBJ_COUNT (the filter trusts confident frames more)
    const uint8_t* contact;      // NULL or frames * MCL_LIMBS: 1 while that limb touches something
    const int8_t* contact_ref;   // NULL or frames * MCL_LIMBS: the MbJoint of the body part a hand touches (the hold
                                 // follows it), -1 the world (the floor, a fixed object)
    float floor_z;               // the floor's height (m)
    const struct McImpact* impacts; // NULL: found here; else these (mocap_clean_joints's, from the joints before the fit)
    int impact_count;
} MocapCleanInput;

typedef struct McImpact {
    int frame;
    int joint;          // the end where it was found (MBJ_L_HAND, MBJ_R_TOES, MBJ_HIPS...)
    float speed_change; // m/s
} McImpact;

typedef struct MocapCleanResult {
    int frames;
    MocapSkelFrame* f;           // frames: the cleaned skeleton
    uint8_t* contact;            // frames * MCL_LIMBS: the contacts used (given or found)
    int impact_count;
    McImpact* impacts;
    int locks;                   // contact spans held
    float lock_max_m;            // the largest correction of a held point (m)
    float balance_max_m;         // the largest shift of the hips for the balance (m)
    int balance_frames;          // standing frames whose CoM was outside the support before (beyond the tolerance)
    int balance_frames_after;    // and after
    float floor_max_m;           // the deepest point under the floor before (m)
    float root_lift_m;           // the largest shift of the root's height by the spline (m)
    float floor_z;               // the floor used (floor_z, or the one the feet gave)
    int flight_frames;           // frames in flight (a jump), never a contact
    float noise_mm;              // the fitted take's noise before the filter (mocap_clean_noise)
    double seconds;
} MocapCleanResult;
void mocap_clean_result_free(MocapCleanResult* r);

// The cleanup of a fitted skeleton (1-4). settings NULL: the defaults. false without memory or frames.
bool mocap_clean_run(const MocapCleanInput* in, const MocapCleanSettings* settings, MocapCleanResult* out);
// All of it from 3D joints (MC5's triangulation, MC6's lifting: frames * MBJ_COUNT * 3, conf frames * MBJ_COUNT or
// NULL): mocap_clean_joints, mocap_skel_fit (its own smoothing off, the floor on) and mocap_clean_run. contact,
// contact_ref as in MocapCleanInput (NULL: the feet found). false without memory or frames.
bool mocap_clean_from_joints(const MocapActorProfile* p, const float* joints3d, const float* conf, int frames, float rate,
                             const uint8_t* contact, const int8_t* contact_ref, float floor_z,
                             const MocapCleanSettings* settings, MocapCleanResult* out);

// --- The pieces ---------------------------------------------------------------------------------------------------
// 0. The joints smoothed before the fit (out and out_conf may not alias the inputs; out_conf NULL: not written; a
// filled hole gets a confidence <= 0.5): the impacts found (at most cap written in impacts, may be NULL), their count.
int mocap_clean_joints(const float* joints3d, const float* conf, int frames, float rate, const MocapCleanSettings* s,
                       float* out, float* out_conf, McImpact* impacts, int cap);
// The impacts of a take's joints (frames * MBJ_COUNT * 3): at most cap written, the count found returned.
int mocap_clean_find_impacts(const float* joints, int frames, float rate, const MocapCleanSettings* s, McImpact* out,
                             int cap);
// The filter alone on frames (in place; the joints recomputed). impacts NULL: none kept.
void mocap_clean_filter(const MocapActorProfile* p, MocapSkelFrame* f, int frames, float rate, const float* conf,
                        const McImpact* impacts, int impact_count, float smooth_ms);
// The feet's contacts (contact[frames * MCL_LIMBS], the hands' left as they are), by s->detect_gate (s NULL: the
// defaults; s->min_contact_ms the shortest contact). MCD_LOW_STILL: the ball of the foot low (within 3.5 cm of its lowest
// in the second around, and near where it stands in the take) and slow along the floor (under a quarter of its swing
// speed, 0.3 to 0.8 m/s: a noisy planted foot still jitters). MCD_GEOMETRY: RGBMocap's gate (see detect_gate). A flight
// (mocap_clean_flight) is never a contact when s->keep_jumps.
void mocap_clean_detect_feet(const float* joints, int frames, float rate, float floor_z, const MocapCleanSettings* s,
                             uint8_t* contact);
// The frames in flight (flight[frames]: 1 while both feet are in an arc that rises 15 cm or more over the lowest around
// and comes back down on both sides, the landing where the fall ends), from the joints (frames * MBJ_COUNT * 3). Returns
// how many.
int mocap_clean_flight(const float* joints, int frames, float rate, uint8_t* flight);
// MC6's feet (frames * 2) into contact (frames * MCL_LIMBS; the hands set to 0).
void mocap_clean_contacts_from_feet(const uint8_t* feet, int frames, uint8_t* contact);
// MC8's hands (left, right: frames each, either NULL): a hand is held while its palm or 3+ fingertips touch a body part
// or a fixed object (not a held object, not a pinch). collider_joint maps a collider id to the MbJoint it is a part of
// (-1: a fixed object in the world; NULL: every collider is in the world). Writes contact and contact_ref (either NULL).
struct MhHandResult;
void mocap_clean_hand_contacts(const struct MhHandResult* left, const struct MhHandResult* right, int frames,
                               int (*collider_joint)(void* user, int id), void* user, uint8_t* contact,
                               int8_t* contact_ref);
// The two bone IK: moves joint j2 (the end of j0 -> j1 -> j2) to target (world), j2's world rotation kept, the bend
// in the limb's plane; the joints recomputed. false when the target was out of reach (the limb stretched toward it).
bool mocap_clean_ik(const MocapActorProfile* p, MocapSkelFrame* f, int j0, int j1, int j2, const float target[3]);
// The noise of a take's joints (frames * MBJ_COUNT * 3), m: the robust sigma of the joints' third differences.
float mocap_clean_noise(const float* joints, int frames);
// The center of mass of a pose's joints (MBJ_COUNT * 3), by the segments' masses of an adult.
void mocap_clean_com(const float* joints, float com[3]);

// --- Quality per span ---------------------------------------------------------------------------------------------
enum { MCQ_GREEN = 0, MCQ_YELLOW, MCQ_RED };
enum { MCQ_R_NONE = 0, MCQ_R_OCCLUSION, MCQ_R_OUT_OF_FRAME, MCQ_R_LOW_CONF, MCQ_R_BLUR, MCQ_R_COUNT };
enum { MCQ_F_OUT_OF_FRAME = 1, MCQ_F_OCCLUDED = 2 }; // per joint and frame

typedef struct McQualityInput {
    int frames;
    float rate;                 // 0: 60
    const float* conf;          // frames * MBJ_COUNT (0..1)
    const uint8_t* flags;       // NULL or frames * MBJ_COUNT: MCQ_F_* (from the 2D: outside the image, covered)
    const float* sharpness;     // NULL or frames: 0 (blurred) .. 1 (sharp), e.g. mocap_quality_sharpness
    const float* error;         // NULL or frames: the solver's mean error (m)
} McQualityInput;

typedef struct McQualitySettings {
    float green, yellow;        // a score >= green is green, >= yellow yellow, else red (0.7, 0.4)
    float min_span_ms;          // shorter spans join their neighbor (250 ms)
} McQualitySettings;
void mocap_quality_settings_default(McQualitySettings* s);

typedef struct McSpan {
    int first, last;            // frames (inclusive)
    int level;                  // MCQ_GREEN / _YELLOW / _RED
    int reason;                 // MCQ_R_* (NONE when green)
    float score;                // the mean score
} McSpan;

// The score per frame (score: frames, may be NULL) and the spans (at most cap written; the count returned).
int mocap_quality_spans(const McQualityInput* in, const McQualitySettings* s, float* score, McSpan* out, int cap);
// The sharpness of a region of a gray image (variance of the Laplacian, mapped to 0..1).
float mocap_quality_sharpness(const uint8_t* gray, int width, int height, int stride, int x0, int y0, int x1, int y1);
const char* mocap_quality_level_label(int level);   // msgid ("Bom", "Revisar", "Ruim")
const char* mocap_quality_reason_label(int reason); // msgid ("Oclusão", "Fora do quadro", "Baixa confiança", "Desfocado")

// --- Redo a span ----------------------------------------------------------------------------------------------------
// Puts src (b - a + 1 frames) over frames [a, b] of f, blended over blend frames inside both ends (smoothstep): frame a
// and b stay the old ones, so the edges are continuous. The joints recomputed.
void mocap_clean_splice(const MocapActorProfile* p, MocapSkelFrame* f, int frames, const MocapSkelFrame* src, int a,
                        int b, int blend);
// Fits frames [a, b] again from the joints (frames * MBJ_COUNT * 3, conf NULL = 1) with these settings (a margin
// around the span is fitted too, so the fit starts settled): [a, b] is replaced, and the change eases in over the
// blend_ms before a and out over the blend_ms after b (those frames are the take's good ones).
bool mocap_clean_redo(const MocapActorProfile* p, MocapSkelFrame* f, int frames, const float* joints3d,
                      const float* conf, int a, int b, const MocapSkelSettings* settings, float blend_ms);
// Replaces frames [a, b] by a smooth bridge from the frames around them (cubic Hermite in the root's place and in each
// bone's rotation, the speeds at both ends kept): for a span lost to an occlusion.
void mocap_clean_bridge(const MocapActorProfile* p, MocapSkelFrame* f, int frames, int a, int b);

// --- The correction layer -----------------------------------------------------------------------------------------
#define MCL_ROOT (-1) // a key on the root's place (bone index otherwise: a MbJoint that is not a tip)

typedef struct McKey {
    int frame, bone;            // bone: MbJoint, or MCL_ROOT
    float rot[4];               // the delta rotation (w x y z): the bone's local rotation becomes base * rot
    float offset[3];            // the root's delta (m, world)
} McKey;

typedef struct McLayer {
    char name[48];
    bool enabled;
    float weight;               // 0..1
    int falloff;                // frames: before the first and after the last key of a bone the delta fades to none
    int count, cap;
    McKey* keys;                // sorted by bone, then frame
} McLayer;

void mocap_layer_init(McLayer* l, const char* name, int falloff);
void mocap_layer_free(McLayer* l);
// Sets (or replaces) the key of bone at frame. false without memory.
bool mocap_layer_set_key(McLayer* l, int frame, int bone, const float rot[4], const float offset[3]);
// The key that makes the composite of base equal to a wanted pose at that frame: a bone's local rotation, or the root.
bool mocap_layer_key_rotation(McLayer* l, const MocapSkelFrame* base, int frame, int bone, const float want[4]);
bool mocap_layer_key_root(McLayer* l, const MocapSkelFrame* base, int frame, const float want[3]);
bool mocap_layer_remove_key(McLayer* l, int frame, int bone);
// The delta of bone at frame (rot w x y z; offset only for MCL_ROOT; either may be NULL), the weight applied.
void mocap_layer_eval(const McLayer* l, int bone, float frame, float rot[4], float offset[3]);
// base (untouched) with the layers on top into out (frames each; out may not alias base). The joints recomputed.
void mocap_layer_apply(const MocapActorProfile* p, const McLayer* layers, int layer_count, const MocapSkelFrame* base,
                       int frames, MocapSkelFrame* out);
// Kept in a take as a track ("clean_layer:<name>", the take's, one row of 10 floats per key) and read back.
struct MocapTake;
bool mocap_layer_to_take(const McLayer* l, struct MocapTake* k);
bool mocap_layer_from_take(McLayer* l, const struct MocapTake* k, const char* name);

#endif

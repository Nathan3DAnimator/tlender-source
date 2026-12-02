// The bench of the hands (MC8 of notas-dev/mocap-por-video-plano.md): two hands of an actor doing known gestures (a
// fist, pointing, a pinch, counting 1 to 5, holding a ball, the palm on the chest) with the truth of every frame (the
// 21 points, the 15 bones' rotations, the contacts), seen by the cameras of a take (four 1080p cameras around the
// actor at 3.2 m and a webcam close to the hands), and what the networks would give from them: each point projected,
// hidden by the fingers, the palm, the ball and the body in front of it (geometry), with the networks' noise (a
// fraction of the hand's size in the image, correlated in time, outliers), the network's metric 3D of the hand and the
// wrist from the body's solver. The measures (mhs_metrics): the error of every finger joint (mm) and bone (degrees),
// the stability (the frame-to-frame jitter), the hidden hand (its jumps), the contacts and the ms per frame.
//
// The observations are simulated, not rendered: the solver's quality is measured against a known truth; the network
// itself is measured on real images against its Python reference (tlender_tests mocap-hands). The MC4 bench
// (mocap_synth.c, rendered) has no fingers: its mannequin's hands are ellipsoids.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mocap_hands.h"

#define MHS_MAX_CAMS 6

typedef enum MhsGesture {
    MHS_G_OPEN = 0, MHS_G_FIST, MHS_G_POINT, MHS_G_PINCH, MHS_G_COUNT1, MHS_G_COUNT2, MHS_G_COUNT3, MHS_G_COUNT4,
    MHS_G_COUNT5, MHS_G_HOLD, MHS_G_PALM_BODY, MHS_G_N
} MhsGesture;
const char* mhs_gesture_name(int g); // "aberta", "punho", "apontar", "pinça", "contar 1".., "segurar", "palma no peito"

typedef struct MhsTake {
    double rate;                       // frames per second (the cameras' and the truth's)
    int frames;
    double* t;
    MhHandModel model[2];              // the actor's true hands (MH_LEFT, MH_RIGHT)
    MhPose* pose[2];                   // per frame
    float (*pts[2])[MH_POINTS][3];
    float (*local[2])[MH_BONES][4];
    uint32_t* contact[2];              // the true contacts (MH_C_*)
    uint8_t* gesture[2];               // the gesture (MhsGesture) while held; 255 in a transition
    uint8_t* hidden[2];                // 1: the hand is out of every view (behind something, out of the frames)
    float (*ball[2])[4];               // the held ball (center, radius; radius 0: none)
    MhCollider body[2];                // the torso and the head (fixed: the actor stands)
    int cams;
    MhCam cam[MHS_MAX_CAMS];
    char cam_name[MHS_MAX_CAMS][24];
} MhsTake;

// The take (seconds of each gesture fixed; ~18 s at `rate`). seed: the actor's hands and the small moves.
bool mhs_generate(MhsTake* k, double rate, uint32_t seed);
void mhs_free(MhsTake* k);

// The noise of a network
typedef struct MhsNoise {
    float frac;          // sigma of a point, per axis, as a fraction of the hand's length in the image
    float tip_mult;      // the fingertips' sigma times this
    float temporal;      // AR(1) correlation of the error from frame to frame (0..1)
    float outlier;       // the chance of a point far off in a frame (0.25 of the hand's size)
    float conf_seen, conf_hidden; // the confidence the network gives a visible and a hidden (guessed) point
    float hidden_mult;   // a hidden point's sigma times this
    float local3d_mm;    // the network's metric 3D: sigma per point (mm; depth twice this); 0: not given
    float local3d_scale; // its hand's size against the actor's (the network's average hand)
    float wrist_mm;      // the body's wrist: sigma (mm); 0: not given
} MhsNoise;
void mhs_noise_crop(MhsNoise* n);  // the hand network in its enlarged crop (MediaPipe)
void mhs_noise_body(MhsNoise* n);  // only the body network's 21 points of the hand (RTMW, small in its input)

// The observation state of one hand (the correlated noises)
typedef struct MhsObsState {
    uint32_t rng;
    float err[MHS_MAX_CAMS][MH_POINTS][2];
    float wrist_err[3];
    float l3_err[MH_POINTS][3];
    bool init;
} MhsObsState;

// What the networks give for frame f of a hand through the cameras cams[0..ncams) (the views point into k->cam).
void mhs_observe(const MhsTake* k, int f, int hand, const int* cams, int ncams, const MhsNoise* nz, MhsObsState* st,
                 MhObs* out);
// The body's capsules at frame f (the torso and the head).
int mhs_colliders(const MhsTake* k, int f, MhCollider* out, int cap);
// The fraction of points seen (conf >= 0.5 of the visible confidence) by each camera, over the take, for a hand.
void mhs_visibility(const MhsTake* k, int hand, float out[MHS_MAX_CAMS]);

// --- The measures ----------------------------------------------------------------------------------------------------
typedef struct MhsMetrics {
    int frames;
    double joint_mm;          // the 20 finger joints relative to the wrist (the hand's own shape and turn), mean
    double tip_mm;            // the 5 fingertips, the same
    double world_mm;          // all 21 in the world (the wrist's own error included)
    double rot_deg;           // the 15 bones' rotations (relative to their parents), mean angle
    double hand_rot_deg;      // the hand's frame (the wrist's rotation)
    double jitter_deg;        // mean |change per frame of the result - change of the truth| over the 21 angles
    double jitter_truth_deg;  // the truth's own mean |change per frame| (the scale)
    double hidden_mm;         // the joints' error while the hand is hidden (context only)
    double hidden_jump_deg;   // the largest change of an angle in one frame around the hidden spans
    double hidden_jump_truth_deg; // the truth's own largest change there
    double contact_precision, contact_recall; // the fingertips and the palm on the body and the ball (per frame and bit)
    double pinch_precision, pinch_recall;
    double pinch_gap_mm;      // |thumb-index tip distance - the truth's| while the truth pinches
    double ms;                // the solver's time per frame (ms)
    double gesture_mm[MHS_G_N], gesture_deg[MHS_G_N];
    int gesture_frames[MHS_G_N];
} MhsMetrics;

// Measures a hand's result (res[k->frames]) against the truth; ms: the time per frame to report.
void mhs_metrics(const MhsTake* k, int hand, const MhHandResult* res, double ms, MhsMetrics* m);
// Two hands' measures together (frame weighted)
void mhs_metrics_merge(const MhsMetrics* a, const MhsMetrics* b, MhsMetrics* out);

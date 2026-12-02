// What the camera did not see stays still (the mocap by video's "presence").
//
// A video seldom shows the whole body all the time: a webcam shows the chest up, an arm leaves the frame, the actor
// walks in after the start. The 2D networks still answer for every point (a hip glued to the frame's lower edge, a
// knee guessed under the table) and the 3D solve turns those guesses into limbs that thrash. Here each bone follows
// the video only where its two ends are seen; elsewhere:
//   - a bone never seen in the take stays at rest (the T pose: arms out, legs straight down);
//   - out of the frame for a short while (up to 2 s): it holds the last pose seen (before it first shows up, the first
//     one) and turns into the next one in the gap's last moment (no pop);
//   - out for longer: it eases to rest (half a second) and back into the pose it shows up in. A leg seen for half a
//     second in a webcam take does not freeze in that pose for the whole take.
//   MOCAP_PRESENCE_HOLD always holds (however long), MOCAP_PRESENCE_REST always eases to rest.
//   - flicker is ignored: unseen gaps shorter than ~0.12 s keep the tracking, seen runs shorter than ~0.2 s don't count.
// The hips unseen (or both legs unseen) keep only their turn about the vertical (the body's lean goes to the spine, so the chest stays where
// the video put it), their place over the floor is held the same way, and their height puts the lower foot on the
// floor (z = 0). Pure: no UI, no scene, no networks; the PC and Android.
#ifndef TLENDER_MOCAP_PRESENCE_H
#define TLENDER_MOCAP_PRESENCE_H

#include <stdbool.h>
#include <stdint.h>

#include "mocap_bench.h" // MbJoint, MBJ_COUNT
#include "mocap_skel.h"  // MocapActorProfile, mocap_skel_fk

// COCO-WholeBody's 2D points (mocap_nn.h's 133, the first 23: the body and the feet) as seen joints. kp: 133 * 3
// (x, y in pixels, confidence) of one frame; a point counts when confident and inside the frame (not on its edge, where
// the networks put the points they guess outside it; a limb's point also needs its parent and a bone not collapsed).
// vis: NULL, or MBJ_COUNT visibilities 0..1 of a network that knows when a point is out of the frame or hidden
// (BlazePose's; < 0: unknown): the legs need > 0.5, the forearms and hands > 0.2. seen: MBJ_COUNT flags OR-ed in
// (several cameras add up).
void mocap_presence_from_2d(const float* kp, int width, int height, const float* vis, uint8_t* seen);
// The same per 2D point (the 23 body and feet points of kp): 1 when the picture really shows it (inside the frame, its
// parent seen or itself well inside, a leg's bone not collapsed on the frame's edge). The calibration of several
// cameras and their triangulation use only these (a webcam's guessed legs made two cameras' geometry wrong).
void mocap_presence_points(const float* kp, int width, int height, uint8_t ok[23]);
// A 2D point in pixels inside the frame with the margin the networks need (2.5% of each side)?
bool mocap_presence_in_frame(float x, float y, int width, int height);

typedef struct MocapPresenceReport {
    uint8_t ever_seen[MBJ_COUNT]; // the joint's bone followed the video somewhere in the take
    int held_frames;              // bone-frames held or at rest
    int rest_bones;               // bones never seen (at rest)
    int held_bones;               // bones seen only part of the take (held where unseen)
    bool root_held;               // the hips were held somewhere
} MocapPresenceReport;

// The motion (frames on a uniform grid at rate; joints frames * MBJ_COUNT * 3, rot frames * MBJ_COUNT * 4 as
// mocap_skel.h's MocapSkelFrame, conf frames * MBJ_COUNT) changed in place by the rules above; the joints rebuilt from
// the rotations by prof. seen: frames * MBJ_COUNT, from mocap_presence_from_2d. mode: MOCAP_PRESENCE_*. False when
// nothing was changed.
enum { MOCAP_PRESENCE_AUTO = 0, MOCAP_PRESENCE_HOLD, MOCAP_PRESENCE_REST };
bool mocap_presence_apply(const MocapActorProfile* prof, int frames, double rate, float* joints, float* conf, float* rot,
                          const uint8_t* seen, int mode, MocapPresenceReport* rep);

// One camera's shake out of a motion (the same layout as mocap_presence_apply): every bone's turn through a median over
// three video frames (source_fps: the video's rate; a one-frame pop goes) and a centered Gaussian (no lag: 0.08 s on
// the hips, spine, neck and head, 0.035 s on the limbs), the hips' place over 0.15 s; the joints rebuilt.
void mocap_motion_steady(const MocapActorProfile* prof, int frames, double rate, float* joints, float* rot, float source_fps);

// One camera's trunk made a spine's: the turn from the pelvis to the upper chest spread evenly over the spine's three
// bones (at most 110 degrees, the pelvis takes the rest), the neck at most 60 degrees (the head keeps its turn). Then its
// turns that come and go (the 3D guess spinning or tumbling the body for a few frames, the actor leaning into the lens
// with the shoulders off the picture): each frame's turn in the world (the hips', then the upper chest's) against the
// most typical one of the 0.6 s around it; a frame more than 40 degrees away is turned back (fully past 70). A real turn,
// however fast, keeps going: its middle frame is its window's typical one. Returns the frames changed; joints rebuilt.
int mocap_motion_despin(const MocapActorProfile* prof, int frames, double rate, float* joints, float* rot);

#endif

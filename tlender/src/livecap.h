// Live capture of the face and the body (plan item I15): the VMC protocol (OSC messages over UDP, the open protocol the
// face and body trackers of the VTuber programs send: VSeeFace, XR Animator, Warudo, the phone apps that speak it) read
// into a frame, a source skeleton built from what the sender says, and the take recorder that turns what came in into
// ordinary keys.
//
// What a frame holds: the 52 ARKit blend shape values (/VMC/Ext/Blend/Val, names as Apple's: "jawOpen"), and the bones
// of the humanoid by Unity's names (/VMC/Ext/Bone/Pos: "Hips", "LeftUpperArm"...), each with its local position and
// rotation, plus the avatar's root (/VMC/Ext/Root/Pos). The sender's space is Unity's: Y up, left handed, the avatar
// facing +Z; in Tlender (Z up, facing -Y) a point (x, y, z) is (-x, -z, y) and a rotation (w, x, y, z) is (w, x, z, -y).
// The local rotations are those of a normalized humanoid (VRM): every bone with no rotation in the T pose.
//
// The parser and the recorder are pure (no socket, no ImGui), the receiver is a non-blocking UDP socket polled once per
// redraw. Nothing here starts by itself: the receiver only opens when the user presses Connect.
#ifndef TLENDER_LIVECAP_H
#define TLENDER_LIVECAP_H

#include <stdbool.h>
#include <stddef.h>

#include "math3d.h"

#define LC_DEFAULT_PORT 39539 // the VMC protocol's usual port (the receiver side)
#define LC_ARKIT_COUNT 52

// The humanoid bones (Unity's HumanBodyBones names, in that order).
typedef enum LcBone {
    LCB_HIPS = 0, LCB_LEFT_UPPER_LEG, LCB_RIGHT_UPPER_LEG, LCB_LEFT_LOWER_LEG, LCB_RIGHT_LOWER_LEG, LCB_LEFT_FOOT,
    LCB_RIGHT_FOOT, LCB_SPINE, LCB_CHEST, LCB_NECK, LCB_HEAD, LCB_LEFT_SHOULDER, LCB_RIGHT_SHOULDER, LCB_LEFT_UPPER_ARM,
    LCB_RIGHT_UPPER_ARM, LCB_LEFT_LOWER_ARM, LCB_RIGHT_LOWER_ARM, LCB_LEFT_HAND, LCB_RIGHT_HAND, LCB_LEFT_TOES,
    LCB_RIGHT_TOES, LCB_LEFT_EYE, LCB_RIGHT_EYE, LCB_JAW,
    LCB_LEFT_THUMB_PROXIMAL, LCB_LEFT_THUMB_INTERMEDIATE, LCB_LEFT_THUMB_DISTAL,
    LCB_LEFT_INDEX_PROXIMAL, LCB_LEFT_INDEX_INTERMEDIATE, LCB_LEFT_INDEX_DISTAL,
    LCB_LEFT_MIDDLE_PROXIMAL, LCB_LEFT_MIDDLE_INTERMEDIATE, LCB_LEFT_MIDDLE_DISTAL,
    LCB_LEFT_RING_PROXIMAL, LCB_LEFT_RING_INTERMEDIATE, LCB_LEFT_RING_DISTAL,
    LCB_LEFT_LITTLE_PROXIMAL, LCB_LEFT_LITTLE_INTERMEDIATE, LCB_LEFT_LITTLE_DISTAL,
    LCB_RIGHT_THUMB_PROXIMAL, LCB_RIGHT_THUMB_INTERMEDIATE, LCB_RIGHT_THUMB_DISTAL,
    LCB_RIGHT_INDEX_PROXIMAL, LCB_RIGHT_INDEX_INTERMEDIATE, LCB_RIGHT_INDEX_DISTAL,
    LCB_RIGHT_MIDDLE_PROXIMAL, LCB_RIGHT_MIDDLE_INTERMEDIATE, LCB_RIGHT_MIDDLE_DISTAL,
    LCB_RIGHT_RING_PROXIMAL, LCB_RIGHT_RING_INTERMEDIATE, LCB_RIGHT_RING_DISTAL,
    LCB_RIGHT_LITTLE_PROXIMAL, LCB_RIGHT_LITTLE_INTERMEDIATE, LCB_RIGHT_LITTLE_DISTAL,
    LCB_UPPER_CHEST,
    LCB_COUNT
} LcBone;
const char* livecap_bone_name(int bone); // "Hips"
int livecap_bone_find(const char* name); // -1
int livecap_bone_parent(int bone);       // -1 for the hips
// The VRM name of the bone ("hips", "leftUpperArm"), what charmap_role_from_vrm reads.
void livecap_bone_vrm_name(int bone, char* out, size_t cap);

typedef struct LiveFrame {
    float blend[LC_ARKIT_COUNT]; // 0..1, in face_arkit_name order
    bool has_blend[LC_ARKIT_COUNT];
    bool has_bone[LCB_COUNT];
    vec3 bone_pos[LCB_COUNT];    // local position (Tlender's axes, meters)
    float bone_rot[LCB_COUNT][4]; // local rotation (Tlender's axes), w x y z
    bool has_root;
    vec3 root_pos;
    float root_rot[4];
    bool has_time;
    float sender_time;           // /VMC/Ext/T: the sender's seconds
    int messages;                // messages understood since the frame was cleared
    int blend_applies;           // /VMC/Ext/Blend/Apply seen
} LiveFrame;
void livecap_frame_clear(LiveFrame* f);
// Unity's axes to Tlender's.
vec3 livecap_point_from_unity(float x, float y, float z);
void livecap_rot_from_unity(float x, float y, float z, float w, float out_wxyz[4]);

// One UDP datagram (an OSC message or a bundle, bundles nested). What it carries is merged into f. Returns the number
// of messages understood, -1 when the datagram is not OSC.
int livecap_parse_osc(const unsigned char* data, int len, LiveFrame* f);

// --- Writing OSC (the test sender, and a sender for the tests of other programs) -----------------------------------------
typedef struct OscWriter {
    unsigned char* buf;
    int len, cap;
    bool overflow;
} OscWriter;
void osc_begin_bundle(OscWriter* w);
// A message: types is the OSC type tag without the comma ("sf", "sfffffff"); the arguments follow, strings as
// const char*, floats as double (C's promotion), ints as int.
void osc_message(OscWriter* w, const char* address, const char* types, ...);

// --- The receiver ---------------------------------------------------------------------------------------------------------
typedef struct LiveReceiver LiveReceiver;
LiveReceiver* livecap_open(int port, char* err, size_t err_cap); // NULL with the reason
void livecap_close(LiveReceiver* r);
int livecap_port(const LiveReceiver* r);
// Reads every datagram waiting (never blocks) into f. Returns the datagrams read; *last_arrival (may be NULL) gets the
// tl_time_seconds of the last one.
int livecap_poll(LiveReceiver* r, LiveFrame* f, double* last_arrival);
// Sends a datagram to 127.0.0.1:port (the tests, the in-app test).
bool livecap_send_local(int port, const void* data, int len);

// --- The recorder ---------------------------------------------------------------------------------------------------------
// One sample per frame received: its time and what it held (only the bones and blend shapes the take has).
typedef struct LiveSample {
    double t;
    LiveFrame f;
} LiveSample;
typedef struct LiveTake {
    LiveSample* s;
    int count, cap;
    double t0;
} LiveTake;
void livetake_free(LiveTake* k);
bool livetake_add(LiveTake* k, double t, const LiveFrame* f);
double livetake_seconds(const LiveTake* k);
// The take at time t (seconds from its start): blend values and positions linear, rotations by slerp between the two
// samples around t. Bones or shapes missing from a sample keep the last value seen.
void livetake_sample(const LiveTake* k, double t, LiveFrame* out);

#endif

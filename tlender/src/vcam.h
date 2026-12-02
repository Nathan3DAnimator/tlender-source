// The phone as a virtual camera (Unreal's VCam) of the PC's scene: Tlender Mobile sends the phone's orientation and its
// on-screen sticks over the Wi-Fi (mocap_link.h, the same link as the mocap's phone cameras) and the PC moves the camera
// that is filming (render_find_camera: the cut of the Ctrl+B markers at this frame, the scene's camera, the active one).
// Not the viewport: the camera object itself. This file is the pure part (no App, no network): the math of the rotation
// relative to the moment the phone connected or recentered, the smoothing, the sticks, and which frames a recording
// keys. vcam_scene.h applies it to a scene; app_vcam.c / ui_vcam.c are the program's side.
//
// Frames. The phone sends the rotation of its screen's frame (X to the screen's right, Y to its top, Z out of the screen
// toward the user, as the user sees it in any orientation: vcam_screen_quat) in its sensor's world (Z up against
// gravity, the heading free: Android's game rotation vector). A Blender camera looks along its -Z with Y up and X right,
// so the screen's frame is the camera's: the phone filming through its back is the camera filming. Both worlds have
// Z up, so a turn of the phone around gravity turns the camera around the scene's Z (the horizon never tilts by itself).
//
// The rotation applied (vcam_target_rotation): with W = phone_now * phone_ref^-1 (the phone's turn since the reference,
// in its world) and Y the turn about Z from the phone's heading to the camera's at the reference,
//     camera = Rz(turn) * Y * W^s * Y^-1 * camera_ref           (relative: the default)
//     camera = Rz(turn) * Y * phone_now                          (absolute tilt: the phone's pitch and roll as they are)
// s is the sensitivity (1: the phone's turn as is) and turn what the right stick turned since the reference; a stick set
// to tilt adds a turn about the camera's own X at the end (Rx(tilt) on the right).
//
// Position: with ARCore tracking on the phone (vcam_arcore.h) it also sends where it is (meters, the same Z-up world;
// its orientation then comes from ARCore too, q_source 1). Each step the PC adds the phone's move since the last
// message, turned by Rz(turn) * Y and times the position scale, to where the sticks put the camera: walking with the
// phone walks the camera, the sticks still add to it, and losing the tracking only stops the moving (no jump when it
// comes back). A change of the orientation's source takes the reference again (the two worlds' headings differ).
#ifndef TLENDER_VCAM_H
#define TLENDER_VCAM_H

#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

// What the phone sends (~60 a second). Quaternions are (w, x, y, z), as math3d.h's.
typedef struct VcamInput {
    uint32_t seq;        // bumped by every message
    double time;         // the phone's clock (s)
    float q[4];          // the screen's frame in the sensor's world
    bool q_valid;        // false: the phone has no rotation sensor (only the sticks move the camera)
    float move[2];       // left stick: x to the right, y forward (-1..1)
    float lift;          // right stick, vertical: up (+) and down
    float turn;          // right stick, horizontal: turn right (+) and left
    float lens_mm;       // the zoom: the lens it asks for (0: leave the camera's)
    uint32_t recenter;   // counters: each press bumps it (a message lost never loses a press)
    uint32_t record;
    // since the controls became configurable (the phone's preferences)
    float tilt;          // a stick set to tilt: up (+) and down
    float speed;         // the sticks' speed times this (0: 1)
    float focus_m;       // the focus distance it asks for (0: leave the camera's)
    float fstop;         // the aperture it asks for (0: leave)
    uint32_t buttons[5]; // counters of VcamButton
    int q_source;        // 0: the rotation sensor, 1: ARCore
    bool pos_valid;      // ARCore is tracking: pos holds where the phone is
    float pos[3];        // meters, Z up
} VcamInput;

// The buttons besides Recenter and Record (VcamInput.buttons)
typedef enum VcamButton {
    VCB_PLAY = 0,     // play / pause the scene
    VCB_PREV_FRAME,
    VCB_NEXT_FRAME,
    VCB_NEXT_CAMERA,  // the next camera of the scene becomes the target
    VCB_DOF,          // depth of field on / off
    VCB_COUNT
} VcamButton;

// What the PC tells the phone (~8 a second): the camera it moves and the take
typedef struct VcamFeedback {
    char camera[64];        // the camera's name ("" when none)
    float lens_mm;          // its lens now
    uint32_t camera_serial; // bumped when the camera controlled changes (a cut, another target): the zoom follows it
    bool controlling;       // the PC applies the phone (not paused)
    bool recording;
    bool playing;
    int frame;
    float sensor_mm;        // the sensor along the fitted side (the phone shows the field of view from it)
    float focus_m, fstop;
    bool dof;
} VcamFeedback;

typedef struct VcamSettings {
    float sensitivity;   // the phone's turn times this (0.1..3; 1)
    float smoothing;     // the filter's time constant in seconds (0: none; 0.08)
    float move_speed;    // m/s with the left stick all the way (2)
    float lift_speed;    // m/s with the right stick all the way up or down (1)
    float turn_speed;    // rad/s with the right stick all the way to a side (1)
    bool absolute_tilt;  // pitch and roll are the phone's own (only the heading is relative)
    float tilt_speed;    // rad/s with a stick set to tilt all the way up or down (0.8)
    bool use_position;   // the phone's position (ARCore) moves the camera
    float pos_scale;     // 1 m of the phone = this in the scene (1)
} VcamSettings;
void vcam_settings_default(VcamSettings* s);

typedef struct Vcam {
    VcamSettings set;
    bool attached;
    bool ref_has_q;     // the reference was taken with the phone's orientation (else the first one that comes is)
    float dev_ref[4];   // the phone at the reference
    float cam_ref[4];   // the camera's world rotation at the reference
    float yaw_fix[4];   // Y: the turn about Z from the phone's heading to the camera's
    float turn;         // radians turned by the stick since the reference
    float tilt;         // radians tilted by a stick since the reference
    int q_source;       // the source of the reference's orientation
    bool has_prev_pos;  // the phone's last position (ARCore) is known
    float prev_pos[3];
    vec3 pos;           // where the sticks and the phone's moves put the camera (world)
    float lens;         // the lens asked for
    float last_target[4]; // where the camera aimed at the last step (before the smoothing)
    bool has_target;
    // the filtered placement (what the camera gets)
    vec3 out_pos;
    float out_rot[4];
    float out_lens;
    uint32_t recenter_seen, record_seen; // the phone's counters already handled
    uint32_t buttons_seen[VCB_COUNT];
    bool counters_known;
} Vcam;

void vcam_init(Vcam* v, const VcamSettings* set);
// The camera to move is at this world placement (connected, recentered, a cut to another camera): the phone's current
// orientation becomes the reference, so nothing jumps; the filter starts from there.
void vcam_attach(Vcam* v, vec3 cam_pos, const float cam_rot[4], float lens_mm, const float dev_q[4]);
// The rotation the camera aims at for the phone at dev_q (before the smoothing)
void vcam_target_rotation(const Vcam* v, const float dev_q[4], float out[4]);
// One step of dt seconds: the sticks move the target, the filter follows it. The camera's placement out.
void vcam_step(Vcam* v, const VcamInput* in, float dt, vec3* pos, float rot[4], float* lens);
// The presses since the last call (counters that grew): how many recenters and record presses
void vcam_take_presses(Vcam* v, const VcamInput* in, int* recenters, int* records);
// The same for the other buttons (VcamButton): presses[VCB_COUNT]. Call after vcam_take_presses.
void vcam_take_buttons(Vcam* v, const VcamInput* in, int presses[VCB_COUNT]);
// ARCore's pose (raw: qx qy qz qw tx ty tz, its world Y up) in the Z-up world: rotation (w, x, y, z) and position
void vcam_ar_to_zup(const float raw[7], float q[4], float pos[3]);
// The horizontal field of view (degrees) of a lens on a sensor, and back (the phone's zoom in degrees)
float vcam_fov_deg(float lens_mm, float sensor_mm);
float vcam_lens_from_fov_deg(float fov_deg, float sensor_mm);

// --- Helpers (tested) --------------------------------------------------------------------------------------------
// The screen's frame from the device's (Android's sensor frame: X right, Y top, Z out in the natural orientation) when
// the display is rotated by rotation_deg (Display.getRotation: 0, 90, 180, 270)
void vcam_screen_quat(const float dev_q[4], int rotation_deg, float out[4]);
// A rotation about the scene's Z (radians)
void vcam_quat_rz(float angle, float out[4]);
// The heading of a rotation (where its -Z looks, seen from above; its Y when it looks straight up or down), radians
float vcam_heading(const float q[4]);
vec3 vcam_rotate(const float q[4], vec3 v);
// The angle between two rotations (radians)
float vcam_angle(const float a[4], const float b[4]);
// The filter's weight of a step: 1 - exp(-dt / tau) (1 when tau is 0)
float vcam_smooth_alpha(float dt, float tau);
// The lens of a zoom slider at t (0..1) between lo and hi mm, even steps of the field of view (log), and back
float vcam_lens_from_slider(float t, float lo, float hi);
float vcam_slider_from_lens(float lens, float lo, float hi);

// --- Recording ----------------------------------------------------------------------------------------------------
// Which frames of the play a take keys: each frame shown once, in order; the take ends when the play stops or loops
// back (the next loop would key over it).
typedef struct VcamRecord {
    bool on;
    int start_frame, last_frame;
    int keyed;      // frames keyed
} VcamRecord;
void vcam_record_begin(VcamRecord* r, int frame);
// VCAM_REC_KEY: key this frame; VCAM_REC_SKIP: already keyed; VCAM_REC_END: the take is over (nothing keyed)
enum { VCAM_REC_SKIP = 0, VCAM_REC_KEY = 1, VCAM_REC_END = -1 };
int vcam_record_frame(VcamRecord* r, int frame, bool playing);

// --- The phone's controls (its preferences; ui_vcam.c draws them, vcam_controles.ini keeps them) -------------------
typedef enum VcamControl {
    VCC_STICK_L = 0, VCC_STICK_R, VCC_ZOOM, VCC_FOCUS, VCC_FSTOP, VCC_SPEED, VCC_RECENTER, VCC_RECORD, VCC_PLAY,
    VCC_PREV_FRAME, VCC_NEXT_FRAME, VCC_NEXT_CAMERA, VCC_DOF, VCC_EXIT, VCC_COUNT
} VcamControl;
// What a stick does
typedef enum VcamStickFn {
    VSF_MOVE = 0,   // walk: forward and to the sides
    VSF_LIFT_TURN,  // up and down, turn
    VSF_TURN_TILT,  // turn and tilt (pan and tilt, as a camera head)
    VSF_LIFT_SIDE,  // up and down, to the sides
    VSF_COUNT
} VcamStickFn;
typedef enum VcamZoomUnit { VZU_MM = 0, VZU_FOV, VZU_COUNT } VcamZoomUnit;
typedef struct VcamPlace {
    bool shown;
    float x, y;  // the center, a fraction of the screen (0..1, from the top left)
    float size;  // times the default size (0.5..2)
} VcamPlace;
typedef struct VcamLayout {
    VcamPlace c[VCC_COUNT];
    int stick_fn[2];     // VcamStickFn of the left and right sticks
    int zoom_unit;       // VcamZoomUnit
    bool use_position;   // ARCore runs and sends the phone's position
    float opacity;       // of the controls over the camera's image (0.2..1)
} VcamLayout;
void vcam_layout_default(VcamLayout* l);
// The control's stable name in the file ("stick_l", "zoom"...)
const char* vcam_control_code(int c);
// Text of the file and back (unknown lines skipped, missing ones keep the defaults); false when nothing was read
int vcam_layout_write(const VcamLayout* l, char* out, int cap);
bool vcam_layout_read(VcamLayout* l, const char* text);
// The two sticks change sides (their places and their functions)
void vcam_layout_swap_sticks(VcamLayout* l);
// A stick's position (x right, y up; -1..1) into the input's fields for its function
void vcam_stick_apply(int fn, float x, float y, VcamInput* in);

#endif

// Actions and F-curves (Blender's animation data): an action is a named set of curves, one per animated channel of an
// object or of a bone (by name, so an action plays on any armature with those bones: the AnimGraph's clips). Keys are
// Blender's BezTriples: a value with two handles, the interpolation of the segment after it (Bezier, linear,
// constant or one of Robert Penner's easings), handle types (auto clamped, auto, vector, aligned, free) and the key
// type of the Dope Sheet (keyframe, breakdown, extreme...). Curves extrapolate constant, linear or cyclically.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TL_ACTION_NAME_LEN 64
#define TL_CURVE_BONE_LEN 64
#define TL_CURVE_PROP_LEN 192 // room for a shape key path (key_blocks["name"].value) and a material node input (animprop.h)

// Channels of an F-curve. Objects keep an Euler rotation (radians) in ROT_X..Z; bones a quaternion: x, y, z in
// ROT_X..Z and w in ROT_W. PROP is a named float (FCurve.prop): an AnimGraph parameter, a constraint's influence...
typedef enum AnimChannel {
    CH_LOC_X = 0, CH_LOC_Y, CH_LOC_Z,
    CH_ROT_X, CH_ROT_Y, CH_ROT_Z,
    CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z,
    CH_ROT_W,
    CH_PROP,
    CH_COUNT
} AnimChannel;

// Channel groups (masks), as the Insert Keyframe menu of Blender.
typedef enum KeyChannels { KEY_LOC = 1, KEY_ROT = 2, KEY_SCALE = 4, KEY_ALL = 7 } KeyChannels;

// Interpolation of the segment after a key. The first three keep the values of .tlend v4-v10.
typedef enum KeyInterp {
    INTERP_BEZIER = 0, INTERP_LINEAR = 1, INTERP_CONSTANT = 2,
    INTERP_SINE, INTERP_QUAD, INTERP_CUBIC, INTERP_QUART, INTERP_QUINT, INTERP_EXPO, INTERP_CIRC,
    INTERP_BACK, INTERP_BOUNCE, INTERP_ELASTIC,
    INTERP_COUNT
} KeyInterp;
// Easing of the Penner interpolations. Auto: ease out for Back, Bounce and Elastic, ease in for the others (Blender).
typedef enum KeyEasing { EASE_AUTO = 0, EASE_IN, EASE_OUT, EASE_IN_OUT, EASE_COUNT } KeyEasing;
// HANDLE_PLATEAU (Maya's Plateau tangent, plan item I12): flat at peaks, valleys, holds and at the ends of the curve,
// elsewhere the slope between the neighbors limited so the curve never passes their values. Blender has no such type:
// the .blend export writes it as Auto Clamped.
typedef enum HandleType {
    HANDLE_AUTO_CLAMPED = 0, HANDLE_AUTO, HANDLE_VECTOR, HANDLE_ALIGNED, HANDLE_FREE, HANDLE_PLATEAU, HANDLE_COUNT
} HandleType;
// Blender's keyframe types: only a label and a color in the editors (blocking, breakdowns, holds).
typedef enum KeyType {
    KEYTYPE_KEYFRAME = 0, KEYTYPE_BREAKDOWN, KEYTYPE_MOVING_HOLD, KEYTYPE_EXTREME, KEYTYPE_JITTER, KEYTYPE_GENERATED,
    KEYTYPE_COUNT
} KeyType;
// Before the first and after the last key. The cycles repeat the keyed range (Blender's Cycles modifier; with
// offset each repetition continues from the last value, ping-pong mirrors every other one).
typedef enum Extrapolation { EXTRAP_CONSTANT = 0, EXTRAP_LINEAR, EXTRAP_CYCLE, EXTRAP_CYCLE_OFFSET, EXTRAP_PINGPONG, EXTRAP_COUNT } Extrapolation;

enum { KEY_SEL = 1, KEY_SEL_LEFT = 2, KEY_SEL_RIGHT = 4, KEY_SEL_ANY = 7 };

typedef struct BezKey {
    float frame, value;
    float lx, ly, rx, ry;   // handles, absolute (frame, value)
    float back;             // Back overshoot (1.70158)
    float amplitude, period; // Elastic (0.8, 4.1)
    uint8_t interp;         // KeyInterp of the segment after this key
    uint8_t easing;         // KeyEasing
    uint8_t hl, hr;         // HandleType of the left and right handles
    uint8_t type;           // KeyType
    uint8_t select;         // KEY_SEL* bits
} BezKey;

typedef struct FCurve {
    char bone[TL_CURVE_BONE_LEN];  // "" = the object's own transform, else a bone's name
    char prop[TL_CURVE_PROP_LEN];  // CH_PROP: the property's name
    int channel;                   // AnimChannel
    BezKey* keys;                  // sorted by frame
    int count, cap;
    uint8_t pre, post;             // Extrapolation
    bool mute, lock, hide, select;
    // Noise modifier (Blender's F-Modifier Noise): adds smooth noise of this strength; scale in frames.
    float noise_strength, noise_scale, noise_phase;
    // Runtime: the last Normalize factor and offset of the Graph Editor (fcurve_normalization), not saved.
    float norm_factor, norm_offset;
} FCurve;

typedef struct Action {
    bool used;                     // slot in use (Scene.actions)
    char name[TL_ACTION_NAME_LEN];
    FCurve* curves;
    int curve_count, curve_cap;
    bool manual_range;             // Blender's Manual Frame Range: the clip's length in the AnimGraph
    float range_start, range_end;
    bool cyclic;                   // the clip loops (Cyclic Animation)
    bool is_pose;                  // a pose of the pose library (one frame)
    uint32_t revision;             // bumped on every change through these functions (caches compare it)
    // The pose library's preview (is_pose): a square PNG made through the scene camera (app_posethumb.c), NULL: none.
    // Copied and freed with the action; .tlend v72 "athumb".
    uint8_t* thumb_png;
    int thumb_png_size;
    uint32_t thumb_serial;         // bumped when the preview changes (the UI's texture follows it)
    // The Pose Library (ui_poselib.c, .tlend v90 "apose"): the armature object it was stored from (its "Selected
    // Only" filter; "": any whose bones it names) and who made it for the pipeline (PoseRole)
    char pose_owner[TL_ACTION_NAME_LEN];
    int pose_role;
} Action;
// Who stored a pose (Action.pose_role): the animator (a pose of a shot) or the rigger (a pose of the character, shipped
// with the rig)
typedef enum PoseRole { POSE_ROLE_ANIMATION = 0, POSE_ROLE_RIGGING = 1, POSE_ROLE_COUNT } PoseRole;
// Replaces the preview (a copy of the PNG bytes; NULL / 0 removes it).
bool action_set_thumb(Action* a, const uint8_t* png, int size);

// --- Actions -------------------------------------------------------------------------------------------------------
void action_init(Action* a, const char* name);
void action_free(Action* a);
bool action_copy(Action* dst, const Action* src); // deep copy; false without memory (dst is then empty)
// The curve of a channel ("" bone for the object; prop for CH_PROP), or NULL / -1.
FCurve* action_find_curve(Action* a, const char* bone, int channel, const char* prop);
const FCurve* action_find_curve_c(const Action* a, const char* bone, int channel, const char* prop);
int action_curve_index(const Action* a, const char* bone, int channel, const char* prop);
// The curve, created (empty, Blender's defaults) when missing. Curves stay grouped: the object's first, then each
// bone's in the order they appear, channels in order. NULL without memory.
FCurve* action_ensure_curve(Action* a, const char* bone, int channel, const char* prop);
void action_remove_curve(Action* a, int index);
void action_remove_empty_curves(Action* a);
// First and last key over every curve (false when there are none). The clip range: the manual one when set.
bool action_key_range(const Action* a, float* start, float* end);
void action_clip_range(const Action* a, float* start, float* end);
void action_rename_bone(Action* a, const char* from, const char* to);
int action_key_count(const Action* a);
void action_touch(Action* a); // marks a change made directly on the curves (revision)

// --- Curves --------------------------------------------------------------------------------------------------------
void fcurve_init(FCurve* c, const char* bone, int channel, const char* prop);
void fcurve_free(FCurve* c);
bool fcurve_copy(FCurve* dst, const FCurve* src);
// Default (rest) value of a channel: 1 for scale and the quaternion's w, 0 for the others.
float anim_channel_default(int channel);
// Key nearest to frame within 0.01 (Blender's threshold), -1.
int fcurve_find_key(const FCurve* c, float frame);
// Inserts a key, or sets the value of the key on that frame. The new key takes Blender's defaults (Bezier, auto
// clamped handles, keyframe type) and the handles are recalculated. Returns its index, -1 without memory.
int fcurve_insert(FCurve* c, float frame, float value);
int fcurve_insert_ex(FCurve* c, float frame, float value, int interp, int key_type);
void fcurve_delete_key(FCurve* c, int index);
int fcurve_delete_selected(FCurve* c); // returns how many
// Sorts by frame and merges keys on the same frame (the selected one wins, else the later in the array), then
// recalculates the handles.
void fcurve_sort(FCurve* c);
// The same without merging: keys dragged across others pass over them (relatório #103: a key moved over another
// deleted it); the drag merges what stays on one frame when it ends (anim_keys_merge_doubles).
void fcurve_sort_keep(FCurve* c);
// Handles of the auto, auto clamped, vector and aligned keys (Blender's BKE_fcurve_handles_recalc). Cyclic
// extrapolation makes the first and last keys see each other, so a loop is smooth across the seam.
void fcurve_handles_recalc(FCurve* c);
// Value at frame (with extrapolation and the noise modifier). An empty curve gives the channel's default.
float fcurve_eval(const FCurve* c, float frame);
// Blender's BKE_fcurve_correct_bezpart on a segment (x0,y0)-(x3,y3) with handles (x1,y1), (x2,y2): each handle longer
// in time than the segment is scaled down to it.
void bezpart_correct(float x0, float y0, float* x1, float* y1, float* x2, float* y2, float x3, float y3);
// The same with every segment constant (the stepped preview of blocking).
float fcurve_eval_stepped(const FCurve* c, float frame);
// Index of the last key at or before frame, -1 before the first.
int fcurve_key_before(const FCurve* c, float frame);

// --- Curve tools (Graph Editor) ------------------------------------------------------------------------------------
// Euler filter: turns of 2 pi between neighboring keys of a rotation curve removed (Blender's Discontinuity Filter).
int fcurve_euler_filter(FCurve* c);
// Clean Channels: keys that the curve would interpolate anyway (within threshold) removed. Returns how many.
int fcurve_clean(FCurve* c, float threshold, bool selected_only);
// Smooth Keys: each selected key moves toward the average of its neighbors (Blender's Gaussian-like smooth).
void fcurve_smooth(FCurve* c, float factor);
// Decimate: removes the selected keys that change the curve the least until ratio of them remain.
int fcurve_decimate(FCurve* c, float ratio);
// Moves the selected keys (and handles with them) by (dframe, dvalue). Handles selected on their own move alone.
void fcurve_translate_selected(FCurve* c, float dframe, float dvalue);
// Tween (Tween Machine / Blender's Blend to Neighbor): the selected keys go between the previous and next unselected
// keys: factor 0 the previous, 1 the next, below 0 / above 1 overshoot.
void fcurve_tween_selected(FCurve* c, float factor);
// Ease presets for the selected keys: in and out handle lengths (0..1 of the segment), flat at the key.
void fcurve_set_handles_selected(FCurve* c, int handle_type);
void fcurve_set_interp_selected(FCurve* c, int interp);
void fcurve_set_easing_selected(FCurve* c, int easing);
void fcurve_set_key_type_selected(FCurve* c, int type);
// Snap selected keys to whole frames (and values to the current value when given).
void fcurve_snap_frames_selected(FCurve* c);
bool fcurve_has_selected(const FCurve* c);
void fcurve_select_all(FCurve* c, bool select);

// --- Normalize (Graph Editor) --------------------------------------------------------------------------------------
enum { FCURVE_NORM_FREEZE = 1, FCURVE_NORM_PREVIEW = 2 };
// The range Blender's Normalize maps to -1..1 (fcurve_scene_coord_range_get): the keys, Bezier segments sampled by
// forward differencing (up to 32 steps, by the segment's length), Back / Elastic segments evaluated; PREVIEW: only the
// keys in [preview_start, preview_end]. false without keys.
bool fcurve_norm_range(const FCurve* c, bool preview, float preview_start, float preview_end, float* lo, float* hi);
// Blender's normalization_factor_get: drawn value = (value + offset) * factor, the range on -1..1 (a flat curve on 0
// with factor 1). The result is remembered in the curve; FREEZE gives the remembered one instead (while keys are
// moved, so they follow the mouse, and with Auto Normalization off). The value of a drawn y: y / factor - offset.
float fcurve_normalization(FCurve* c, int flags, float preview_start, float preview_end, float* offset);

// --- Easing (Robert Penner's, as Blender's BLI_easing) --------------------------------------------------------------
float anim_ease(int interp, int easing, float time, float begin, float change, float duration, float back, float amplitude,
                float period);

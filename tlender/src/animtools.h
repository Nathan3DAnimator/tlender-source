// The animator's tools of the Animation Timeline (ui_anim_timeline.c), the ones animators praise most in Maya's
// AnimBot, aTools and Tween Machine and in Blender's Animaide: blend sliders (tween, blend to neighbor / default,
// push-pull, ease, time offset), key nudging, inserting and removing inbetweens, retiming a selection, staggering
// channels (and the overlap of a chain), the key reducer, smart keys that keep the curve's shape, keys on twos,
// selecting keys by their color (type), applying stored poses and baking a control to a locator (world space switch,
// aim). No UI: everything works on the curves an AnimFilter gives (anim.h), so the tests run it.
#pragma once
#include <stdbool.h>

#include "anim.h"

// --- Blend sliders (Tween Machine, AnimBot's Blend, Animaide) ----------------------------------------------------------
// What a slider does with a key; the factor goes from -1 to 1 (beyond overshoots).
typedef enum AtBlendMode {
    AT_TWEEN = 0,         // between the previous and the next key: -1 the previous, 0 halfway, 1 the next
    AT_BLEND_NEIGHBOR,    // from the key's value toward the previous (< 0) or the next (> 0) key
    AT_BLEND_DEFAULT,     // toward the channel's rest value (> 0), away from it (< 0)
    AT_PUSH_PULL,         // away from (> 0) or toward (< 0) the straight line between the neighbors
    AT_EASE,              // the neighbors joined by an S curve: > 0 eases out of the previous, < 0 into the next
    AT_TIME_OFFSET,       // the curve's own values earlier (< 0) or later (> 0) in time, the keys staying put
    AT_SCALE_AVERAGE,     // away from (> 0) or toward (< 0) the average of the keys being changed in the curve
    AT_BLEND_COUNT
} AtBlendMode;
const char* at_blend_name(int mode); // msgid
const char* at_blend_tip(int mode);  // msgid

typedef struct AtSlider AtSlider;
// The keys a slider changes: the selected keys of the filtered curves; when none is selected, the key of each animated
// curve at frame (inserted there with the curve's value when missing). Neighbors of a run of selected keys are the
// unselected keys around it. NULL when nothing is animated.
AtSlider* at_slider_begin(Scene* s, const AnimFilter* f, float frame);
int at_slider_count(const AtSlider* sl);   // keys it changes
// Sets every key from its original value (the drag can go back and forth).
void at_slider_apply(AtSlider* sl, int mode, float factor);
// keep false: the original values back and the inserted keys removed. Frees.
void at_slider_end(AtSlider* sl, bool keep);
// One step at once (buttons, tests): begin, apply, end. Returns the keys changed.
int at_blend(Scene* s, const AnimFilter* f, float frame, int mode, float factor);

// --- Keys in time ---------------------------------------------------------------------------------------------------
// AnimBot's Nudge: the selected keys (none selected: the keys at frame) move by delta frames. Returns how many moved.
int at_nudge(Scene* s, const AnimFilter* f, float frame, float delta);
// Insert / Remove Inbetween: every key after frame moves by delta (> 0 makes room). Removing only takes frames that
// are free in every curve (no key closer than the step). Returns the frames actually moved (0: nothing).
int at_inbetween(Scene* s, const AnimFilter* f, float frame, int delta);
// Retime: the span of the selected keys (across every curve) grows by delta frames from its first key, the keys in it
// spread on whole frames; with ripple the keys after it follow. Returns the keys moved; false-like 0 without a span.
int at_retime(Scene* s, const AnimFilter* f, float delta, bool ripple);
// The same to a length in frames (the last selected key minus the first).
int at_retime_to(Scene* s, const AnimFilter* f, float length, bool ripple);

// --- Stagger, overlap ----------------------------------------------------------------------------------------------
enum {
    AT_STAGGER_ROTATION = 1, // only the rotation curves (the overlap of a chain)
    AT_STAGGER_WRAP = 2,     // cyclic actions: keys wrap inside the loop (fcurve_cycle_offset) instead of sliding out
    AT_STAGGER_HIERARCHY = 4 // the order is the bones' depth in their chain (else the objects', then the bones' order)
};
// AnimBot's Stagger / Offset: each target (an object, or a bone) of the filter moves by its rank times step frames;
// targets with selected keys move only those. Returns the targets moved.
int at_stagger(Scene* s, const AnimFilter* f, float step, int flags);
// Overlap / follow-through: the selected bones' rotation curves staggered by their depth in the chain (wrapped in
// cyclic actions). Returns the bones moved.
int at_overlap(Scene* s, const AnimFilter* f, float step);

// --- Key reducer, smart key, keys on twos --------------------------------------------------------------------------
// Removes the keys (selected_only: the selected ones) the curve can lose while staying within tolerance of its old
// values at every frame; tolerance is a fraction of the curve's value range (0.01 = 1 %). First and last keys stay.
int at_reduce(Scene* s, const AnimFilter* f, float tolerance, bool selected_only);
// Smart Key: a key at frame on every animated curve of the filter, splitting the Bezier segment there so the curve
// keeps its exact shape (the handles around become aligned). Returns the keys added.
int at_smart_key(Scene* s, const AnimFilter* f, float frame);
// The same on one curve (an editable one without a key at frame): false when nothing was added.
bool at_smart_key_curve(FCurve* c, float frame);
// Keys every step frames over [start, end] (the values the curves had), the other keys in it removed; stepped makes
// the new keys constant (blocking). Returns the keys made.
int at_bake_steps(Scene* s, const AnimFilter* f, int start, int end, int step, bool stepped);

// --- Keys by color ---------------------------------------------------------------------------------------------------
// The keyframe types are the keys' colors (Blender's theme): the selected keys (none: the keys at frame) take it.
int at_set_key_type(Scene* s, const AnimFilter* f, float frame, int key_type);
// Selects the keys of that type (extend keeps the selection). Returns how many.
int at_select_key_type(Scene* s, const AnimFilter* f, int key_type, bool extend);
// The interpolation (KeyInterp) / both handles' type (HandleType) of the selected keys (none: the keys at frame), and a
// smoothing pass (fcurve_smooth's factor: each key toward its neighbors' average; none selected: the keys at frame).
// Return how many keys changed. (Subchat AN-B: the Spline and Polish stages, the animator's pie.)
int at_set_interp(Scene* s, const AnimFilter* f, float frame, int interp);
int at_set_handles(Scene* s, const AnimFilter* f, float frame, int handle_type);
int at_smooth(Scene* s, const AnimFilter* f, float frame, float factor);

// --- Poses ---------------------------------------------------------------------------------------------------------
// Applies a pose action (Action.is_pose) to an armature: each bone the pose has (flipped: its mirror's, with mirrored
// values) blends toward it; only_selected leaves the unselected bones (when any is selected). Returns the bones set.
int at_pose_apply(Armature* a, const Action* pose, float blend, bool flipped, bool only_selected);

// --- Locators (AnimBot's Bake to Locator, Space Switch, Aim) -----------------------------------------------------------
// A new empty "LOC_<target>" follows the target (an object, or bone of an armature object) every frame of
// [start, end] as keys (its world transform); the target then follows it: Copy Transforms (aim false) or, with aim, a
// Damped Track at the locator placed `aim_distance` along the target's Y axis. Moving the locator now moves (or aims)
// the target in world space. Returns the locator's index, -1.
int at_bake_to_locator(Scene* s, int object, int bone, int start, int end, bool aim, float aim_distance);
// Back from the locator: the target's final transform keyed every frame of [start, end] on its own curves (base
// layer), the constraint toward the locator removed and the locator deleted. Returns the frames baked, 0 when the
// target has no locator.
int at_bake_from_locator(Scene* s, int object, int bone, int start, int end);
// The locator the target follows (a Copy Transforms or Damped Track toward an "LOC_" empty), -1.
int at_locator_of(const Scene* s, int object, int bone);

// --- Markers by character --------------------------------------------------------------------------------------------
// A marker belongs to every character ("" owner) or to one object; the character of an object is its armature (the
// object itself for an armature, else its parent armature or the armature of its Armature modifier).
const char* at_character_of(const Scene* s, int object);
bool at_marker_shown(const Scene* s, const TimeMarker* m, const char* character);

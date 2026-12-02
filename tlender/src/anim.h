// Animation of the scene: actions (action.h) on Maya-like animation layers. Each object has an action per layer
// (Object.layer_action): its curves animate the object's transform, its bones (by name) and named properties. The
// layers stack bottom to top: the base layer sets the values, then additive layers add their curves times their
// weight and override layers replace the result below (blended by the weight). Keys inserted on a layer are solved
// so the evaluated result is the current pose (as Maya does), so an additive layer stores offsets.
#pragma once
#include <stdbool.h>

#include "scene.h"

// --- Actions of the scene (slots: indices stay valid while used) ---------------------------------------------------
Action* scene_action(Scene* s, int index);                // NULL for a free or invalid slot
const Action* scene_action_c(const Scene* s, int index);
int scene_add_action(Scene* s, const char* name);        // empty, the name made unique; -1 without memory
int scene_copy_action(Scene* s, int src);                // "Walk" -> "Walk.001"
// Frees the slot; objects and AnimGraph clips that used it lose it.
void scene_remove_action(Scene* s, int index);
int scene_find_action(const Scene* s, const char* name);
void scene_rename_action(Scene* s, int index, const char* name);
int scene_action_users(const Scene* s, int index);      // object layers and AnimGraph clips using it
// The object's action on a layer; create makes it when missing ("CubeAction" on the base layer, "Cube.Layer" above).
Action* anim_object_action(Scene* s, int object, int layer, bool create);
// The armature an object's bone curves animate (its own for an armature object), NULL.
Armature* anim_object_armature(Scene* s, int object);

// --- Layers ---------------------------------------------------------------------------------------------------------
void anim_layers_reset(Scene* s);   // just the base layer (any weight curves freed)
void anim_layers_free(Scene* s);    // weight curves of every layer
bool anim_layers_copy(AnimLayer* dst, const AnimLayer* src, int count); // deep (weight curves)
// New layer on top of the stack, made active. Returns its index, -1 when full.
int anim_layer_add(Scene* s, const char* name, int mode);
// Removes a layer (never the base); the actions only it used are freed.
void anim_layer_remove(Scene* s, int layer);
void anim_layer_move(Scene* s, int layer, int dir); // up (+1) or down (-1), never below the base
float anim_layer_weight(const Scene* s, int layer, float frame);
bool anim_layer_enabled(const Scene* s, int layer); // not muted, and soloed when any layer is
// Maya's Merge Layers: the layer's effect is baked into the one below at the keys of both, then it is removed.
bool anim_layer_merge_down(Scene* s, int layer);
// Maya's Extract: the curves of the selected objects (bones of `posed` when >= 0: its selected bones) move from the
// layer to a new layer above with the same mode and weight. Returns the new layer, -1.
int anim_layer_extract(Scene* s, int layer, int posed);
// Membership: the selected objects get (or lose) their action on the layer.
int anim_layer_add_selected(Scene* s, int layer);
int anim_layer_remove_selected(Scene* s, int layer);
bool anim_layer_key_weight(Scene* s, int layer, float frame); // a key of the current weight
bool anim_layer_has_member(const Scene* s, int layer, int object);

// --- Keys -----------------------------------------------------------------------------------------------------------
enum {
    KEYF_AVAILABLE = 1, // only the channels that already have a curve on the layer (Blender's Only Insert Available)
    KEYF_NEEDED = 2,    // skip channels whose curve already has this value (Only Insert Needed)
    KEYF_REPLACE = 4,   // only keys already on the frame are replaced (Blender's Auto Keying mode Replace)
};
// Keys the channels (KEY_* mask) of an object on a layer, solved so the stack evaluates to the current transform.
// Returns the number of curves keyed; -1 when the layer is locked, -2 when its weight is 0 there.
int anim_key_object(Scene* s, int object, float frame, int channels, int layer, int flags);
// The same for single channels of the object: a mask of 1 << CH_* (location, Euler rotation, scale). The Channel
// Box keys one channel at a time with it (channel_box.h).
int anim_key_object_channels(Scene* s, int object, float frame, unsigned ch_mask, int layer, int flags);
// Removes the keys at frame of those channels of the object on the layer; returns how many.
int anim_unkey_object_channels(Scene* s, int object, float frame, unsigned ch_mask, int layer);
// The same for a bone of an armature object (its pose channel).
int anim_key_bone(Scene* s, int object, int bone, float frame, int channels, int layer, int flags);
// A named property (AnimGraph parameter, constraint influence) on a layer: the value is stored as is.
int anim_key_prop(Scene* s, int object, const char* bone, const char* prop, float value, float frame, int layer);
// Removes the keys at frame on the layer; returns how many.
int anim_unkey_object(Scene* s, int object, float frame, int layer);
int anim_unkey_bone(Scene* s, int object, int bone, float frame, int layer);
// KEY_* groups of a target ("" = the object, else a bone name) that have curves on the layer, or keys at frame.
int anim_target_channels(const Scene* s, int object, int layer, const char* bone, float frame, bool at_frame);
// keyed[b] = 1 for each bone of the object's armature with a key at frame on the layer (one pass over the curves, for
// the editors that mark every bone: the picker). keyed has room for the armature's bone_count; false when no armature.
bool anim_bones_keyed(const Scene* s, int object, int layer, float frame, uint8_t* keyed, int bone_count);

// --- Evaluation -----------------------------------------------------------------------------------------------------
// Every object's layers at frame (into loc/rot/scale and the bones' pose channels), then the AnimGraphs.
void anim_evaluate_scene(Scene* s, float frame);
void anim_evaluate_object(Scene* s, int object, float frame); // layers only
// Value of a named property through the layers, fallback when no layer has it.
float anim_prop_value(const Scene* s, int object, const char* bone, const char* prop, float frame, float fallback);
// The layers' values of a target at frame (no AnimGraph or constraints): loc xyz, rot xyz (a bone's quaternion x y z),
// scale xyz and the quaternion's w; channels no layer animates keep their current values.
void anim_target_values(const Scene* s, int object, int bone, float frame, float out[10]);
// Nearest keyframes of a target (any layer) strictly before and after frame; false when one side has none.
bool anim_target_neighbor_keys(const Scene* s, int object, int bone, float frame, float* prev, float* next);

// --- Keys of many curves (timeline, Dope Sheet, Graph Editor) --------------------------------------------------------
typedef struct AnimFilter {
    bool selected_only;  // only the selected objects
    int layer;           // -1: every layer
    bool all_bones;      // false: the selected bones of an armature (all when none is selected)
    int object;          // >= 0: only this object
    bool shape_keys;     // only the shape key values (the Dope Sheet's Shape Key Editor)
    const struct ChannelSet* set; // only the channels of this set (channel_set.h), NULL: no set
} AnimFilter;
typedef struct AnimCurveRef {
    int object, layer, bone; // bone -1: the object's own curve (or a property)
    Action* action;
    FCurve* curve;
} AnimCurveRef;
typedef void (*AnimCurveFn)(Scene* s, const AnimCurveRef* r, void* user);
void anim_each_curve(Scene* s, const AnimFilter* f, AnimCurveFn fn, void* user);
// The timeline's: selected objects, the active layer, the selected bones (or all).
AnimFilter anim_filter_timeline(const Scene* s);
void anim_keys_select_all(Scene* s, const AnimFilter* f, int action); // 0 select, 1 deselect, 2 invert
// Selects the keys at frame (extend keeps the others). Returns whether there were any.
bool anim_keys_select_at(Scene* s, const AnimFilter* f, float frame, bool extend);
void anim_keys_select_range(Scene* s, const AnimFilter* f, float f0, float f1, bool extend);
// Box selection over frames [f0, f1]: mode 0 replaces the selection, 1 adds, 2 removes (Blender's Set / Add / Subtract).
void anim_keys_box(Scene* s, const AnimFilter* f, float f0, float f1, int mode);
// Blender's Select Left / Right (Ctrl+click, [ and ]): the keys before or after frame (frame included).
void anim_keys_select_side(Scene* s, const AnimFilter* f, float frame, bool right, bool extend);
// Moves the selected keys by delta frames without merging them into the keys they pass (a drag); the caller merges
// what stays on one frame at its end (anim_keys_merge_doubles: the moved key wins).
void anim_keys_move_selected(Scene* s, const AnimFilter* f, float delta);
void anim_keys_scale_selected(Scene* s, const AnimFilter* f, float pivot, float factor);
void anim_keys_mirror_selected(Scene* s, const AnimFilter* f, float pivot);
int anim_keys_duplicate_selected(Scene* s, const AnimFilter* f, float offset); // the copies become the selection
// After a move: keys left on one frame of a curve become one (a cancelled Shift+D leaves the copies on the originals).
void anim_keys_merge_doubles(Scene* s, const AnimFilter* f);
int anim_keys_delete_selected(Scene* s, const AnimFilter* f);
void anim_keys_set_interp_selected(Scene* s, const AnimFilter* f, int interp);
void anim_keys_set_easing_selected(Scene* s, const AnimFilter* f, int easing);
void anim_keys_set_handles_selected(Scene* s, const AnimFilter* f, int handle_type);
void anim_keys_set_type_selected(Scene* s, const AnimFilter* f, int key_type);
void anim_keys_snap_selected(Scene* s, const AnimFilter* f);
int anim_keys_selected_count(Scene* s, const AnimFilter* f);
bool anim_keys_any_at(Scene* s, const AnimFilter* f, float frame);
// Nearest key after (dir > 0) or before (dir < 0) frame; false if none.
bool anim_adjacent_key(Scene* s, const AnimFilter* f, float frame, int dir, float* out);
// Curve tools on every filtered curve with selected keys (Graph Editor menus).
int anim_keys_clean(Scene* s, const AnimFilter* f, float threshold);
void anim_keys_smooth(Scene* s, const AnimFilter* f, float factor);
int anim_keys_decimate(Scene* s, const AnimFilter* f, float ratio);
int anim_keys_euler_filter(Scene* s, const AnimFilter* f);
void anim_keys_tween(Scene* s, const AnimFilter* f, float factor);
void anim_curves_set_extrapolation(Scene* s, const AnimFilter* f, int pre, int post, bool selected_curves_only);

// --- Copy / paste -----------------------------------------------------------------------------------------------------
// The selected keys go to the clipboard (per curve, frames relative to the first copied key).
int anim_keys_copy(Scene* s, const AnimFilter* f);
// Pasted at frame onto the active layer of the filtered objects (bones by name; flipped: onto the mirrored bones,
// with the mirrored values). Returns the number of keys pasted.
int anim_keys_paste(Scene* s, const AnimFilter* f, float frame, bool flipped);
bool anim_clipboard_empty(void);
void anim_clipboard_free(void);

// --- Bake -------------------------------------------------------------------------------------------------------------
// Records the final transform of an object (and of its bones: the selected ones, or all), constraints and AnimGraph
// included (Blender's Visual Keying), every step frames of [start, end] as keys on the layer. The object's AnimGraph
// is switched off afterwards; clear_constraints removes the baked bones' constraints. Returns the frames baked.
int anim_bake(Scene* s, int object, int start, int end, int step, int layer, bool selected_bones, bool clear_constraints);

// Values of a bone's mirror: location x and the quaternion's y and z flip sign (Blender's Paste Flipped).
void anim_mirror_bone_values(vec3* loc, float quat[4]);

// --- The timeline's settings in an undo step (MCP fase 2, F6a) -------------------------------------------------------
// Scene.frame_start / frame_end / fps and the preview range were in no undo step: set_frame's start / end and the
// Timeline's fields stayed after Ctrl+Z. app.c's UndoState keeps one of these (plain data, no ownership: copied by
// value, nothing to free), captured with the step and put back by the restore. frame_current is not in it: moving in
// time is not an undo step (op_frame_set), as in Blender; the restore only re-evaluates at the current frame. Main
// thread (the undo's).
typedef struct SceneTimeState {
    int frame_start, frame_end;
    float fps;
    bool use_preview;
    int preview_start, preview_end;
} SceneTimeState;
void scene_time_capture(SceneTimeState* out, const Scene* s);
void scene_time_restore(Scene* s, const SceneTimeState* st); // the other fields of the scene stay

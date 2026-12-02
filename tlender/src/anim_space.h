// Spaces and world transforms for the animator (AN-C of the animation review): the tools animators use most in
// animBot, Animo, Unreal's Animation Mode, MotionBuilder and Blender's Copy Global Transform.
//
// - Space switch without a jump: a control (a bone, or an object) changes the space it follows (its rig parent, the
//   world, the root, the hips, another control, an object, or an auto-rig "Space" value) over a frame range while its
//   keys are compensated so the pose in the world does not change.
// - Temporary space: the control follows a locator (in the world, or in another control's space) over a range; one
//   call goes there and the next one bakes it back (animtools.h's locators underneath).
// - Copy / paste the world transform: one pose or a whole range, onto another control or frame, every frame or only
//   on the keys, mirrored or not.
// - Sticky (hold in the world): the control stays put in the world over a range, fading in and out, while the rest
//   of the body moves (its keys compensated).
// - Keying groups (MotionBuilder): a channel set (channel_set.h) of kind CHSET_KEYING_GROUP keys all its members
//   when one of them is keyed.
// - Smart bake: the constraints (or a space) baked into the control's keys only on the frames that already had keys
//   (the control's or its targets'), or every N frames, instead of a key per frame.
//
// No UI: everything works on the scene (the tests run it). The keys go on a layer (the stack is solved, anim.h); the
// frames around a range keep what they had (the curves are split there without changing their shape).
#pragma once
#include <stdbool.h>

#include "anim.h"

// --- Frames a tool keys ------------------------------------------------------------------------------------------------
typedef enum AsFrames {
    AS_FRAMES_EVERY = 0, // every frame of the range
    AS_FRAMES_KEYS,      // only the frames that already have keys (the range's ends too)
    AS_FRAMES_STEP,      // every `step` frames (the range's ends too); other keys in the range go away
    AS_FRAMES_COUNT
} AsFrames;
const char* as_frames_name(int mode); // msgid

typedef struct AsRange {
    int start, end; // frames, end >= start (start == end: one frame)
    int frames;     // AsFrames
    int step;       // AS_FRAMES_STEP
    int layer;      // the layer that takes the keys (the stack is solved so the result is the asked pose)
} AsRange;
AsRange as_range(int start, int end, int frames, int step, int layer);

typedef struct AsReport {
    int frames;        // frames keyed
    float worst_error; // the largest difference left between the asked and the evaluated world matrices
} AsReport;

// The frames a range keys for a control, sorted (with_targets: the keys of its constraints' targets count as keys too,
// for a smart bake). Returns how many (at most cap).
int as_frames_of(Scene* s, int object, int bone, const AsRange* r, bool with_targets, int* out, int cap);

// --- World matrices -----------------------------------------------------------------------------------------------------
// A control's world matrix as the scene was last evaluated (a bone: its armature object's world times its pose).
mat4 as_control_world(const Scene* s, int object, int bone);
// The scene evaluated at a frame (animation, rig, world matrices); frame_current follows.
void as_evaluate(Scene* s, int frame);
// Keys the control at frame so it evaluates to `world` there (iterating through its constraints). Returns the error left
// (largest element difference), < 0 when the layer refused the key (locked, weight 0).
float as_put_world(Scene* s, int object, int bone, int frame, mat4 world, int layer);
// The mirror of a world matrix for a control: across the armature's X = 0 for a bone (with the bone's X axis flipped,
// as mirrored bones are), across the world's X = 0 for an object.
mat4 as_mirror_world(const Scene* s, int object, int bone, mat4 world);

// --- Spaces --------------------------------------------------------------------------------------------------------------
typedef enum AsSpaceKind {
    AS_SPACE_PARENT = 0, // the control's own parent (every space constraint off)
    AS_SPACE_WORLD,      // the world (a Child Of toward the "SPACE_World" empty, made when needed)
    AS_SPACE_TARGET,     // another control or an object (a Child Of toward it)
    AS_SPACE_PROP,       // a value of the control's space property (the auto-rig's "Space")
    AS_SPACE_KIND_COUNT
} AsSpaceKind;
#define AS_WORLD_EMPTY "SPACE_World"

typedef struct AsSpace {
    int kind;                // AsSpaceKind
    char object[TL_NAME_LEN]; // TARGET: the target object ("": the control's own armature)
    char bone[TL_NAME_LEN];   // TARGET: a bone of it ("": the object itself)
    char prop[32];            // PROP: the property's name
    float value;              // PROP: its value
    char label[96];           // translated, for the menus
} AsSpace;

// The spaces a control offers: its parent, the world, the root and the hips of its rig, every Child Of it already has
// (and, for an auto-rig control, the values of its "Space" property instead). Returns how many (at most cap).
int as_space_list(Scene* s, int object, int bone, AsSpace* out, int cap);
// A space toward another control (tbone >= 0) or object.
AsSpace as_space_toward(const Scene* s, int object, int tobject, int tbone);
// Which of the list the control follows at the scene's last evaluation (-1: none of them).
int as_space_active(Scene* s, int object, int bone, const AsSpace* list, int n);
// Switches the control to the space over [start, end] (the old one back at end + 1) and keys it (r->frames) so its
// world pose is the same as before. Returns the frames keyed, 0 when nothing could be done.
int as_space_switch(Scene* s, int object, int bone, const AsSpace* to, const AsRange* r, AsReport* rep);

// --- Temporary space (animBot / Animo's temp locator) --------------------------------------------------------------------------
// Whether the control follows a temporary locator now.
bool as_temp_space_on(const Scene* s, int object, int bone);
// One button, there and back: without a locator, a "LOC_<control>" locator is baked over the range (on every frame, or
// only on the control's keys) and the control follows it; space_object >= 0 puts the locator in that control's space
// (space_bone >= 0: a bone of it) so it moves with it. With a locator, the control's motion is baked back (r->frames)
// and the locator deleted. Returns > 0 when done (the locator's index + 1 going there, the frames coming back), 0.
int as_temp_space(Scene* s, int object, int bone, const AsRange* r, int space_object, int space_bone, bool aim);

// --- World transform clipboard (Blender's Copy Global Transform) ---------------------------------------------------------------
typedef struct AsWorldClip {
    int count;  // matrices (1: one pose)
    int first;  // the frame of the first
    mat4* m;
} AsWorldClip;
// Copies the control's world matrix at every frame of [start, end] (start == end: one pose). Frees what clip had.
bool as_world_copy(Scene* s, int object, int bone, int start, int end, AsWorldClip* clip);
void as_world_clip_free(AsWorldClip* clip);
// The world matrix the paste gives a frame: one pose everywhere, or a range's matrix at the same offset from r->start.
mat4 as_world_clip_at(const AsWorldClip* clip, const AsRange* r, int frame);
// Pastes onto the control over the range (r->frames: every frame or only its keys; start == end: that frame), mirrored
// or not. Returns the frames keyed.
int as_world_paste(Scene* s, int object, int bone, const AsWorldClip* clip, const AsRange* r, bool mirror, AsReport* rep);

// --- Sticky (hold in the world) -------------------------------------------------------------------------------------------------
enum { AS_STICKY_ROTATION = 1 }; // the orientation is held too (else only the place; the rotation stays animated)
// The control stays where it is at r->start in the world over [start, end], blending in over ease_in frames before and out
// over ease_out after (a smooth step); keys on every frame of [start - ease_in, end + ease_out]. Returns the frames keyed.
int as_sticky(Scene* s, int object, int bone, const AsRange* r, int ease_in, int ease_out, int flags, AsReport* rep);
// How much of the hold acts at a frame: 1 inside, a smooth step over the ease frames, 0 outside.
float as_sticky_weight(const AsRange* r, int ease_in, int ease_out, int frame);

// --- Previews: the result's trail before applying ---------------------------------------------------------------------------------
// The positions the control would have (world) at each frame of the tool's frames, without changing anything (the scene is
// evaluated back at its current frame). Returns how many points (at most cap); frames[i] is each point's frame (may be NULL).
int as_preview_sticky(Scene* s, int object, int bone, const AsRange* r, int ease_in, int ease_out, int flags, vec3* out, int* frames,
                      int cap);
int as_preview_paste(Scene* s, int object, int bone, const AsWorldClip* clip, const AsRange* r, bool mirror, vec3* out, int* frames,
                     int cap);

// --- Smart bake --------------------------------------------------------------------------------------------------------------------
// Whether the control has constraints a bake would take into its keys (IK solvers excluded).
bool as_has_bakeable(Scene* s, int object, int bone);
// The constraints' result keyed on the control (r->frames: only the keys of the control and of the constraints' targets,
// every N frames or every frame). Over the whole scene range the constraints are removed (and a temporary locator they
// followed deleted); over a part of it their influence is keyed off inside the range. Returns the frames keyed.
int as_smart_bake(Scene* s, int object, int bone, const AsRange* r, AsReport* rep);

// --- Keying groups (MotionBuilder) -------------------------------------------------------------------------------------------------
// Keys every member of a keying group (a channel set) with its current value at frame; object_hint is the object of
// items that name no object. Returns the curves keyed.
int as_keying_group_key(Scene* s, int set, int object_hint, float frame, int layer, int flags);
// After a key on a control (bone "" = the object): the keying groups (kind CHSET_KEYING_GROUP) that have it key their other
// members too. Returns the curves keyed (0 when the scene has no keying group).
int as_keying_groups_after_key(Scene* s, int object, const char* bone, float frame, int layer, int flags);

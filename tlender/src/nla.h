// Non-linear animation (plan items M4a and I13; Blender's NLA): each object has a stack of tracks, each track a row of
// strips, and a strip plays an action over a range of scene frames: scaled, repeated, reversed, blended with what is
// below it (Replace, Combine, Add, Subtract, Multiply) by an influence that fades in and out or is keyed.
//
// The stack sits BELOW the animation layers (anim.h): the tracks are evaluated bottom to top from the channels' rest
// values, then the base layer replaces what its action animates (Blender's active action over the NLA) and the layers
// above add or override as before. An object without tracks evaluates exactly as it did. Push Down turns the action
// of a layer into a strip on a new top track (the layer's mode and weight become the strip's blend and influence).
//
// Studio clips (I13): a strip can warp its time by a curve (Time Warp), enter by inertialization instead of a
// crossfade, carry an offset that matches a bone with the clip before it (the foot stays where it was) and play a
// sound with the clip.
//
// The tracks live in Scene.nla (NULL until the first one), tracks of one object in stack order (bottom first). Saved
// in the .tlend (v92, optional line "nla"); the .blend importer and exporter read and write them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

#define TL_NLA_NAME_LEN 64
#define TL_NLA_SOUND_LEN 512

// The values are Tlender's; blend_import / blend_export map Blender's.
typedef enum NlaBlend {
    NLA_BLEND_REPLACE = 0, // lower * (1 - influence) + strip * influence
    NLA_BLEND_COMBINE,     // by the channel: location and Euler add, scale multiplies, a bone's quaternion rotates
    NLA_BLEND_ADD,
    NLA_BLEND_SUBTRACT,
    NLA_BLEND_MULTIPLY,
    NLA_BLEND_COUNT
} NlaBlend;
// Outside the strip's range, on a track with nothing else there.
typedef enum NlaExtend {
    NLA_EXTEND_HOLD = 0,     // its first frame before it (only the track's first strip) and its last frame after it
    NLA_EXTEND_HOLD_FORWARD, // only its last frame after it
    NLA_EXTEND_NOTHING,
    NLA_EXTEND_COUNT
} NlaExtend;
// How a strip enters (I13).
typedef enum NlaEnter {
    NLA_ENTER_BLEND = 0, // the influence ramps over blend_in frames (Blender's)
    NLA_ENTER_INERTIAL,  // full influence at once; the difference to the pose before decays over blend_in frames
    NLA_ENTER_COUNT
} NlaEnter;

typedef struct NlaStrip {
    char name[TL_NLA_NAME_LEN];
    int action;               // Scene.actions slot, -1: none (the strip does nothing)
    float start, end;         // scene frames; end = start + (act_end - act_start) * scale * repeat
    float act_start, act_end; // the part of the action it plays
    float scale, repeat;      // 1, 1
    float blend_in, blend_out; // frames of the automatic influence ramps
    float influence;          // 0..1, used with use_influence (the curve wins when it has keys)
    int blend;                // NlaBlend
    int extend;               // NlaExtend
    bool mute, reversed, select;
    bool use_influence;       // the influence is the user's (value or curve) instead of the blend in / out ramps
    FCurve influence_curve;   // over scene frames (keys own memory: nla_copy)
    // --- I13 --------------------------------------------------------------------------------------------------------
    bool use_time;            // Time Warp: the action frame comes from time_curve (over scene frames)
    bool time_cyclic;         // the warped time wraps inside the action range
    FCurve time_curve;
    int enter;                // NlaEnter
    char match_bone[TL_CURVE_BONE_LEN]; // the bone matched with the clip before ("": none)
    float match_offset[3];    // armature space: added to the strip's parentless bones (nla_strip_match_bone)
    char sound[TL_NLA_SOUND_LEN]; // a sound file played with the clip ("": none)
    float sound_volume;       // 1
} NlaStrip;

typedef struct NlaTrack {
    char name[TL_NLA_NAME_LEN];
    int object;               // Scene.objects index
    bool mute, solo, lock, select;
    NlaStrip* strips;         // sorted by start, never overlapping
    int count, cap;
} NlaTrack;

typedef struct NlaData {
    NlaTrack* tracks;
    int count, cap;
} NlaData;

// --- The scene's tracks -------------------------------------------------------------------------------------------------
void nla_free(NlaData* d);                 // the tracks and d itself (NULL is fine)
NlaData* nla_copy(const NlaData* d);       // deep; NULL for NULL, for no tracks or without memory
int nla_track_total(const Scene* s);       // every object's
NlaTrack* nla_track(Scene* s, int track);  // NULL when out of range
const NlaTrack* nla_track_c(const Scene* s, int track);
int nla_object_track_count(const Scene* s, int object);
// The object's k-th track from the bottom (index into the scene's tracks), -1.
int nla_object_track(const Scene* s, int object, int k);
bool nla_object_has(const Scene* s, int object); // any track with a strip
// A new empty track on top of the object's stack (name made unique among them; NULL: "NlaTrack"). -1 without memory.
int nla_track_add(Scene* s, int object, const char* name);
void nla_track_remove(Scene* s, int track);
// Swaps the track with the object's next (+1, up the stack) or previous (-1) one; the new index, -1 when at the end.
int nla_track_move(Scene* s, int track, int dir);
// Not muted, and soloed when one of the object's tracks is.
bool nla_track_enabled(const Scene* s, int track);

// --- Strips ---------------------------------------------------------------------------------------------------------------
void nla_strip_init(NlaStrip* st, const char* name);
void nla_strip_free(NlaStrip* st);
bool nla_strip_copy(NlaStrip* dst, const NlaStrip* src);
// A strip of the action starting at start (its clip range, scale 1, repeat 1, Replace, Hold), kept sorted. -1 when the
// track has no room there (strips never overlap), the action is invalid or without memory.
int nla_strip_add(Scene* s, int track, int action, float start);
// The same for a strip already filled (the importer, the file): takes src's curves. -1 when it overlaps.
int nla_strip_insert(Scene* s, int track, NlaStrip* src);
void nla_strip_remove(Scene* s, int track, int strip);
// The end from the start, the action range, the scale and the repeat.
void nla_strip_update_end(NlaStrip* st);
// Whether [start, end] is free on the track (ignore: a strip index that doesn't count, -1).
bool nla_track_room(const NlaTrack* t, float start, float end, int ignore);
// Moves a strip in time (keeping its length), stopping at its neighbors. Returns the start it got.
float nla_strip_move(Scene* s, int track, int strip, float start);
// Sets the scale / the repeat (limited so the strip doesn't run into the next one). Returns the value it got.
float nla_strip_set_scale(Scene* s, int track, int strip, float scale);
float nla_strip_set_repeat(Scene* s, int track, int strip, float repeat);
// Moves a strip to another track of the same object when there is room. Returns its index there, -1.
int nla_strip_to_track(Scene* s, int track, int strip, int dst_track);
void nla_select_all(Scene* s, int object, bool select); // object -1: every object's strips
// Duplicates a strip onto a new track above its own (Blender's Shift+D puts it where there is room). The new track.
int nla_strip_duplicate(Scene* s, int track, int strip);
// Splits a strip at frame (inside it): two strips playing the two halves of the action. false outside or for repeats.
bool nla_strip_split(Scene* s, int track, int strip, float frame);

// --- Time and influence -------------------------------------------------------------------------------------------------
// The action frame a strip plays at a scene frame inside [start, end] (scale, repeat, reverse, Time Warp).
float nla_strip_time(const NlaStrip* st, float frame);
// Its influence there: the keyed curve or the value with use_influence, else the blend in / out ramps.
float nla_strip_influence(const NlaStrip* st, float frame);
// The strip of a track that plays at frame (-1: none): the one over it, else a neighbor that holds. *eval_frame: the
// frame it is evaluated at (clamped to its range when it holds).
int nla_track_strip_at(const NlaTrack* t, float frame, float* eval_frame);

// --- Evaluation (anim.c calls these) ------------------------------------------------------------------------------------
// One strip playing at a frame.
typedef struct NlaPlay {
    const NlaStrip* strip;
    const Action* action;
    int track;        // index into the scene's tracks
    float frame;      // the scene frame it is evaluated at (clamped when it holds)
    float time;       // the action frame
    float influence;
} NlaPlay;
// The object's strips that play at frame, bottom to top (muted tracks and strips, zero influence left out). Returns
// how many (at most cap).
int nla_playing(const Scene* s, int object, float frame, NlaPlay* out, int cap);
// Blends a strip's values of one target (the object or a bone) onto the stack so far. v / mask: the 10 transform
// channels (anim.c's order: loc xyz, rot xyz, scale xyz, rot w) and which are animated; a channel first touched starts
// from its rest value. sv / smask: the strip's.
void nla_blend(float* v, uint16_t* mask, const float* sv, uint16_t smask, int blend, float influence, bool is_bone);
// The stack of a whole object at frame onto acc (as given: the statics). find gives the target of a curve's bone name
// ("" for the object's own curves): 0 the object, 1 + bone index, -1 to leave the curve out.
typedef struct NlaAcc {
    float v[10];
    uint16_t mask; // channels animated so far
} NlaAcc;
typedef int (*NlaFindTarget)(void* user, const char* bone);
void nla_eval_object(const Scene* s, int object, float frame, NlaAcc* acc, int targets, NlaFindTarget find, void* user);
// The stack of one target at frame, on top of v / mask as given (the statics): bone "" is the object. For anim.c's
// single-target evaluation (keying, the Graph Editor's values).
void nla_eval_target(const Scene* s, int object, const char* bone, bool is_bone, float frame, float* v, uint16_t* mask);
// A named property through the stack. false when no playing strip animates it (*value untouched).
bool nla_prop_value(const Scene* s, int object, const char* bone, const char* prop, float frame, float* value);
// Runtime switch: the evaluation reads every curve constant (Scene.anim_stepped) through this.
float nla_curve_value(const Scene* s, const FCurve* c, float time);
// The armature-space offset a strip adds to a parentless bone's location, in the bone's rest axes (match_offset).
// false when the strip has none.
bool nla_strip_bone_offset(const Scene* s, int object, const NlaStrip* st, const char* bone, float out[3]);

// --- Layers and the stack -----------------------------------------------------------------------------------------------
// Blender's Push Down: the object's action on the layer becomes a strip on a new top track and the layer loses it.
// The base layer gives a Replace strip; an additive layer Combine (quaternion rotations and multiplied scale) or Add,
// an override layer Replace, with the layer's weight (and its keys) as the strip's influence. Returns the new track,
// -1 when the object has no action there or without memory.
int nla_push_down(Scene* s, int object, int layer);
// The reverse, to edit a strip's keys: its action goes to the object's base layer (which must be empty) and the strip
// is removed. false when the base layer has an action.
bool nla_strip_to_base(Scene* s, int track, int strip);
// First and last frame of the object's strips; false without strips.
bool nla_object_range(const Scene* s, int object, float* start, float* end);

// --- Studio clips (I13) -------------------------------------------------------------------------------------------------
// Matches a bone between two clips: the strip gets the offset (armature space) that puts the bone, at the strip's first
// frame, where the stack without the strip leaves it at that frame (the clip before, held or still playing). The
// offset moves the strip's parentless bones, so the whole character goes with it. bone "": clears the match. Returns
// the distance the bone would have jumped without the match, -1 when the object has no such bone.
float nla_strip_match_bone(Scene* s, int track, int strip, const char* bone);
// A Time Warp curve for the strip when it has none: two linear keys mapping its range to the action range.
void nla_strip_time_warp_init(NlaStrip* st);
// The sounds that play at frame: for each strip with a sound over it, the path, the seconds into the file and the
// volume. Returns how many (at most cap).
typedef struct NlaSound {
    const char* path;
    float seconds, volume;
    float start_frame; // the scene frame where the clip's sound starts
} NlaSound;
int nla_sounds_at(const Scene* s, float frame, float fps, NlaSound* out, int cap);

// --- Maintenance (scene.c, app.c, fileio.c) -----------------------------------------------------------------------------
void nla_objects_removed(Scene* s, const int* remap, int old_count); // remap[i]: new index, -1 removed
void nla_objects_duplicated(Scene* s, const int* copy_of, int count); // copy_of[i]: the copy of object i, -1
void nla_action_removed(Scene* s, int action);                        // strips using it lose it
int nla_action_users(const Scene* s, int action);
void nla_bone_renamed(Scene* s, int object, const char* from, const char* to); // match_bone
// The tracks of src move to dst (an import through a temporary scene): object i of src is object_base + i of dst and
// action a is act_of[a] (-1: not brought).
void nla_merge(Scene* dst, Scene* src, int object_base, const int* act_of, int act_count);
// Drops tracks of objects that don't exist and strips' actions that don't (after loading a file).
void nla_validate(Scene* s);
const char* nla_blend_name(int blend);   // msgid
const char* nla_extend_name(int extend); // msgid

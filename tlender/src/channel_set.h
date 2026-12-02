// Channel sets (plan item I11; Maya's Channel Sets, selection sets and Character Sets): named sets of animation
// channels and of controls kept in the scene. The active set filters the Graph Editor and the Dope Sheet
// (AnimFilter.set, anim.h); a set also selects its controls. No UI here: the editors' menu is in ui_anim.c.
//
// An item names an object ("" = any object, so a set made on one character works on another with the same bone names),
// a bone ("" = the object's own channels) and a channel: an AnimChannel, or CHSET_ALL for every channel of that control
// (what a selection set or a character set stores). Saved in the .tlend (v92, optional line "chsets").
#pragma once
#include <stdbool.h>

#include "anim.h"

#define CHSET_ALL (-1)
#define TL_CHSET_NAME_LEN 64

typedef enum ChannelSetKind {
    CHSET_CHANNELS = 0, // single channels (Maya's Channel Set)
    CHSET_CONTROLS,     // whole controls (a selection set)
    CHSET_CHARACTER,    // every control of a character (Maya's Character Set)
    CHSET_KEYING_GROUP, // MotionBuilder's keying group: a key on one member keys them all (anim_space.h)
    CHSET_KIND_COUNT
} ChannelSetKind;

typedef struct ChannelSetItem {
    char object[TL_NAME_LEN];
    char bone[TL_CURVE_BONE_LEN];
    char prop[TL_CURVE_PROP_LEN]; // CH_PROP only
    int channel;                  // AnimChannel or CHSET_ALL
} ChannelSetItem;

typedef struct ChannelSet {
    char name[TL_CHSET_NAME_LEN];
    int kind; // ChannelSetKind: a label, the items say what is in the set
    ChannelSetItem* items;
    int count, cap;
} ChannelSet;

typedef struct ChannelSets {
    ChannelSet* sets;
    int count, cap;
    int active; // the set that filters the editors, -1: none (everything is shown)
} ChannelSets;

// --- The scene's sets (Scene.chsets, NULL until the first set) --------------------------------------------------------
int channel_set_count(const Scene* s);
ChannelSet* channel_set_get(Scene* s, int index); // NULL when out of range
int channel_set_find(const Scene* s, const char* name);
// A new empty set, its name made unique ("Braço" -> "Braço.001"); -1 without memory.
int channel_set_add(Scene* s, const char* name, int kind);
void channel_set_remove(Scene* s, int index);
void channel_set_rename(Scene* s, int index, const char* name);
int channel_set_active(const Scene* s);
void channel_set_set_active(Scene* s, int index); // -1: no filter
// The set the editors filter by (the active one), NULL when none.
const ChannelSet* channel_set_filter(const Scene* s);
void channel_sets_free(ChannelSets* cs);                  // the sets and cs itself
ChannelSets* channel_sets_copy(const ChannelSets* cs);    // deep; NULL for NULL or without memory
const char* channel_set_kind_name(int kind);              // msgid

// --- Items ------------------------------------------------------------------------------------------------------------
// Adds an item unless the set already covers it (the same item, or the whole control). Adding a whole control drops the
// single channels of it. Returns whether the set changed.
bool channel_set_add_item(ChannelSet* set, const char* object, const char* bone, int channel, const char* prop);
bool channel_set_remove_item(ChannelSet* set, const char* object, const char* bone, int channel, const char* prop);
// Whether a curve of the object named `object` (a bone's, or the object's own with bone "") is in the set.
bool channel_set_has_channel(const ChannelSet* set, const char* object, const char* bone, int channel, const char* prop);
bool channel_set_has_curve(const ChannelSet* set, const char* object, const FCurve* c);
// Whether any channel of the control is in the set.
bool channel_set_has_control(const ChannelSet* set, const char* object, const char* bone);

// --- From and to the selection --------------------------------------------------------------------------------------
// The selected channels of the filter (FCurve.select; none selected: the curves with selected keys) added to / removed
// from the set. The filter's own set is ignored. Return how many items changed.
int channel_set_add_selected_channels(Scene* s, int set, const AnimFilter* f);
int channel_set_remove_selected_channels(Scene* s, int set, const AnimFilter* f);
// The selected controls as whole controls: the selected bones of the posed armature object (posed >= 0), else the
// selected objects.
int channel_set_add_selected_controls(Scene* s, int set, int posed);
// A character: the object itself and every bone of its armature.
int channel_set_add_character(Scene* s, int set, int object);
// Selects the set's controls: bones of the armatures (their objects stay as they are) and objects for the items of
// the objects themselves. extend keeps the current selection. Returns the controls selected.
int channel_set_select_controls(Scene* s, int set, bool extend);
// Keeps the sets valid when an object or a bone is renamed.
void channel_sets_rename_object(Scene* s, const char* from, const char* to);
void channel_sets_rename_bone(Scene* s, const char* object, const char* from, const char* to);

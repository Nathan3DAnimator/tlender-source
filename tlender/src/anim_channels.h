// The channel list of the Dope Sheet and the Graph Editor (Blender's animation channels), without UI: rows for a
// summary, each object, its bones (Blender's action groups) and their F-curves, built from an AnimFilter, and the
// channel operators: click selection (replace, Ctrl toggles, Shift selects a range from the active channel,
// Ctrl+Shift selects a group's curves), double-click selects the keys, visibility (the Graph Editor's checkbox, H,
// Shift+H, Alt+H), select all, box and delete.
#pragma once
#include <stdbool.h>

#include "anim.h"

typedef enum AnimRowKind { AROW_SUMMARY = 0, AROW_OBJECT, AROW_BONE, AROW_CURVE } AnimRowKind;

typedef struct AnimRow {
    int kind, object, bone, layer, indent; // bone -1: the object's own curves
    FCurve* curve;                         // AROW_CURVE
    Action* action;
    int first, count;                      // its curves in AnimChannels.refs
    bool expandable, expanded;
    char label[96];
} AnimRow;

#define ANIM_CHAN_KEYS 512

typedef struct AnimChannels {
    AnimRow* rows;
    int row_count, row_cap;
    AnimCurveRef* refs; // every curve of the filter, grouped by object and bone (also those of collapsed rows)
    int ref_count, ref_cap;
    // State kept across builds. Keys: object * 4096 for an object row, object * 4096 + bone + 1 for a bone row.
    int toggled[ANIM_CHAN_KEYS], toggled_count;     // expansion flipped (objects start open, bones closed)
    int group_sel[ANIM_CHAN_KEYS], group_sel_count; // selected bone rows (Blender's AGRP_SELECTED)
    const FCurve* active_curve;                     // the active channel, start of a Shift range
    int active_group;                               // active bone row key, -1
} AnimChannels;

typedef enum AnimChanSelect {
    ACH_SELECT_REPLACE = 0, // click: only this channel
    ACH_SELECT_INVERT,      // Ctrl+click: toggles it
    ACH_SELECT_RANGE,       // Shift+click: from the active channel of the same kind to this one
    ACH_SELECT_CHILDREN,    // Ctrl+Shift+click on a bone row: its curves only
} AnimChanSelect;

void anim_channels_init(AnimChannels* ch);
void anim_channels_free(AnimChannels* ch);
// Rows for the curves of the filter (with a summary row first). Labels are translated; layer_names adds the layer of
// each curve (when every layer is shown).
void anim_channels_build(AnimChannels* ch, Scene* s, const AnimFilter* f, bool summary, bool layer_names);
int anim_row_key(const AnimRow* r); // the state key of an object or bone row (-1 for the others)
void anim_channels_toggle_expand(AnimChannels* ch, const AnimRow* r);

bool anim_row_selected(const AnimChannels* ch, const Scene* s, const AnimRow* r);
// Visible in the Graph Editor: a curve not hidden; an object or bone row while any of its curves is.
bool anim_row_visible(const AnimChannels* ch, const AnimRow* r);
void anim_row_set_visible(AnimChannels* ch, const AnimRow* r, bool visible);

void anim_channels_deselect(AnimChannels* ch); // every curve and bone row (objects keep their selection, as Blender)
// Blender's anim.channels_click. map_bones (the filter is not "only selected"): a bone row selects its bone too.
// Object rows select the object only when objects may be selected (object_mode). Returns whether anything changed.
bool anim_channels_click(AnimChannels* ch, Scene* s, int row, int mode, bool map_bones, bool object_mode);
// Blender's anim.channel_select_keys (double-click): every key of the row's curves, the other keys deselected
// unless extend; the row's curves become the selected channels.
void anim_channels_select_keys(AnimChannels* ch, Scene* s, int row, bool extend);
void anim_channels_select_all(AnimChannels* ch, int action); // 0 select, 1 deselect, 2 invert (curves and bone rows)
// Box selection of rows [r0, r1]: mode 0 replace, 1 extend, 2 deselect.
void anim_channels_select_rows(AnimChannels* ch, int r0, int r1, int mode);
// Graph Editor H / Shift+H: the selected (unselected) curves hidden and deselected; with unselected the selected ones
// are made visible. Alt+H: hidden curves shown (and selected when select). Return how many curves changed.
int anim_channels_hide(AnimChannels* ch, bool unselected);
int anim_channels_reveal(AnimChannels* ch, bool select);
// X in the channel list: the selected curves (and those of selected bone rows) removed from their actions. The rows
// are invalid afterwards (build again). Returns how many.
int anim_channels_delete(AnimChannels* ch, Scene* s);

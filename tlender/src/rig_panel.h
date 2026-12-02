// The rig panel (the 3D view's sidebar > Rig Panel; Rigify's "Rig Layers" UI): the bone collections an armature shows
// there (BoneCollection.panel_show) laid out in rows, collections of the same row side by side (panel_row, in collection
// order inside a row), each a button that shows / hides its bones, with the IK/FK tools of the rig's modules below.
// The rigger edits the layout: the order (move in reading order), side by side or on a row of its own, renames.
// Pure data (no ImGui), also in the tests; ui_rigpanel.c draws it.
#pragma once
#include <stdbool.h>

#include "armature.h"

typedef struct RigPanelLayout {
    int rows;
    int row_start[TL_MAX_BONE_COLLECTIONS + 1]; // items[row_start[r] .. row_start[r + 1]) are row r
    int items[TL_MAX_BONE_COLLECTIONS];         // collection indices in reading order
    int count;
} RigPanelLayout;

// The shown collections in reading order (rows by panel_row, then collection order). Returns how many.
int rig_panel_layout(const Armature* a, RigPanelLayout* out);
// Rows 1, 2, 3... with nothing between them, and the shown collections' slots in reading order (the layout unchanged).
void rig_panel_normalize(Armature* a);
// Where a collection is: its row and position in the row (false when not shown).
bool rig_panel_find(const Armature* a, int coll, int* row, int* pos);
// Moves a collection one place back (dir -1) or forward (+1) in reading order: it swaps places with its neighbor
// (in its row, or across rows: each takes the other's place). False at an end or when not shown.
bool rig_panel_move(Armature* a, int coll, int dir);
// Moves a collection's whole row up (-1) or down (+1).
bool rig_panel_move_row(Armature* a, int coll, int dir);
// Side by side with the collection before it (beside: it joins the end of the previous row) or starting a row of its
// own (it and the ones after it in its row go to a new row below). Reading order never changes.
bool rig_panel_set_beside(Armature* a, int coll, bool beside);
bool rig_panel_is_beside(const Armature* a, int coll); // not the first of its row
// Shown in the panel or not (a collection shown again gets a row of its own at the end).
void rig_panel_set_shown(Armature* a, int coll, bool show);
// Swaps two collections (the bones' bits follow; the active one too).
void armature_collection_swap(Armature* a, int i, int j);
// Moves a collection to another index (the ones between shift; bits follow).
void armature_collection_move_to(Armature* a, int from, int to);
// Renames a collection (unique among the armature's: ".001"). False for an empty name.
bool armature_collection_rename(Armature* a, int coll, const char* name);
// The bones of a collection: selected (extend keeps the selection; hidden bones are left alone). Returns how many.
int rig_panel_select(Armature* a, int coll, bool extend);
// Solo: only this collection visible; again (when it already is the only visible one) every collection visible.
void rig_panel_solo(Armature* a, int coll);
// A layout for a generated rig: one row per module group, .L / .R twins side by side, DEF and MCH hidden from the panel.
void rig_panel_auto_layout(Armature* a);

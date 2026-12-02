// Grease Pencil keyframes in the animation editors (Timeline, Animation Timeline, Dope Sheet; plan F7 slice 8,
// notas-dev/grease-pencil.md): which layers an editor's AnimFilter shows and the key operators on them. No UI (the tests
// run it); ui_anim.c calls these next to the anim_keys_* ones. The Graph Editor has no Grease Pencil keys (no values).
//
// Which keys: the OBJ_GPENCIL objects the filter shows: not in the Shape Key Editor, not with a channel set, not in the
// Action Editor (object >= 0 with all_bones; Grease Pencil has no action), the filter's object when it has one, only
// selected objects with selected_only. A slot shared by several objects (Alt+D) is visited once (its first shown object),
// so no operator applies twice.
// Locked layers (Blender): their keys can be selected, but not moved, deleted or retyped.
// Memory: nothing here owns anything but GpKeyDrag (a copy of the slots, drawings shared; freed by gp_anim_drag_end) and,
// since Onda 4, the key clipboard (drawing references; freed by gp_anim_clipboard_clear / the next copy). Main thread only.
#pragma once
#include <stdbool.h>

#include "anim.h"
#include "gpencil.h"
#include "gpencil_undo.h"

// A row of the Dope Sheet: an object's header (layer -1: every layer's keys) or one of its layers (top layer first).
typedef struct GpAnimRow {
    int object, layer;
} GpAnimRow;

bool gp_anim_object_shown(const Scene* s, int object, const AnimFilter* f);
int gp_anim_rows(const Scene* s, const AnimFilter* f, GpAnimRow* out, int cap); // how many (at most cap)

// Every keyframe shown (each slot once). The callback must not insert or remove keyframes.
typedef void (*GpAnimKeyFn)(void* user, int object, int layer, GpFrame* key);
void gp_anim_each_key(Scene* s, const AnimFilter* f, GpAnimKeyFn fn, void* user);
// The keyframes of one row only (header: every layer of the object).
void gp_anim_row_each_key(Scene* s, const GpAnimRow* row, GpAnimKeyFn fn, void* user);

// Blender's keyframe types as the animation editors number them (action.h KeyType; Generated -> Keyframe).
int gp_anim_keytype_of(int gp_type); // GpKeyType -> KeyType
int gp_anim_keytype_to(int keytype); // KeyType -> GpKeyType

int gp_anim_selected_count(Scene* s, const AnimFilter* f);
void gp_anim_select_all(Scene* s, const AnimFilter* f, int action); // 0 select, 1 deselect, 2 invert
// The keys on frame selected (extend keeps the others). Whether there were any.
bool gp_anim_select_at(Scene* s, const AnimFilter* f, int frame, bool extend);
// mode 0 replaces the selection with the keys in [f0, f1] (either order), 1 adds, 2 removes.
void gp_anim_box(Scene* s, const AnimFilter* f, float f0, float f1, int mode);
void gp_anim_select_side(Scene* s, const AnimFilter* f, int frame, bool right, bool extend);
// The keys of a row with f0 <= frame <= f1 (de)selected; the others stay.
void gp_anim_row_select(Scene* s, const GpAnimRow* row, float f0, float f1, bool select);

// The selected keys moved by delta frames (a key landing on an unselected one replaces it). How many moved.
int gp_anim_move_selected(Scene* s, const AnimFilter* f, int delta);
int gp_anim_delete_selected(Scene* s, const AnimFilter* f); // how many went
int gp_anim_set_type_selected(Scene* s, const AnimFilter* f, int keytype); // an editor's KeyType; how many
// The nearest key after (dir > 0) or before (dir < 0) frame.
bool gp_anim_adjacent_key(Scene* s, const AnimFilter* f, float frame, int dir, float* out);

// A drag or a modal move: every step starts again from the keys as they were, so passing over an unselected key does not
// destroy it (only where the drag ends replaces it). Nothing else may change the Grease Pencil data during the drag.
typedef struct GpKeyDrag {
    GpUndo before;
    int delta;   // applied now
    bool active; // false: nothing selected (or no memory): set does nothing
    bool duplicate; // Onda 4 (slice K1): made by gp_anim_duplicate_begin (see below); false for a plain move
} GpKeyDrag;
// Into a zeroed / ended drag.
bool gp_anim_drag_begin(GpKeyDrag* d, Scene* s, const AnimFilter* f);
// The total move from the drag's start (0 restores it). Whether the keys changed since the last call.
bool gp_anim_drag_set(GpKeyDrag* d, Scene* s, const AnimFilter* f, int delta);
void gp_anim_drag_end(GpKeyDrag* d); // frees the copy; the keys stay as the last set left them

// --- Onda 4, slice K1: Shift+D, Ctrl+C, Ctrl+V on Grease Pencil keys (Blender's action.duplicate_move / copy / paste in
// the Dope Sheet and the Timeline: KM_AE_DUPLICATE, KM_AE_COPY, KM_AE_PASTE through anim_editor_keys, which the
// Timeline already calls). Grease Pencil keys hold drawings, not values: a copy SHARES its drawing (refcount + 1, copy
// on write), so duplicating or pasting 1000 keys copies no point. Locked layers: their keys are copied (a read) but
// never duplicated into or pasted into.
//
// Shift+D = Blender's duplicate_move: the selected keys are duplicated and the copies follow the mouse (the editor's G
// modal). Into a zeroed / ended drag: like gp_anim_drag_begin (the snapshot taken BEFORE anything is duplicated), with
// duplicate = true. Then gp_anim_drag_set(delta) restores the snapshot and, for every selected key of an unlocked
// layer, inserts a copy at frame + delta (a copy landing on an unselected key replaces it; landing on its own
// original, delta 0, makes nothing); the copies are selected, the originals deselected (delta != 0). So cancelling
// (set 0, end) leaves the keys as they were, and ui_anim.c pushes ONE undo step "Duplicar keyframes" on confirm and on
// cancel (push_on_cancel, as for the F-Curve keys). False when no GP key is selected (then the F-Curve path alone
// decides: ui_anim.c's condition becomes anim_keys_duplicate_selected(...) || gp_anim_selected_count(...) > 0).
bool gp_anim_duplicate_begin(GpKeyDrag* d, Scene* s, const AnimFilter* f);

// Ctrl+C: the selected keys of the shown layers into the Grease Pencil key clipboard (a module global of
// gpencil_timeline.c, like anim.h's F-Curve clipboard; main thread). Each entry: the GpData's uid, the object's and the
// layer's names, the key's frame, key_type and its drawing (one reference RETAINED by the clipboard). Replaces what it
// held (the old references released). Returns how many keys (0: the clipboard is left as it was, as Blender).
int gp_anim_copy(Scene* s, const AnimFilter* f);
bool gp_anim_clipboard_empty(void);
// The editors' Ctrl+C: the F-Curve keys (anim_keys_copy) and, unless graph (the Graph Editor has no Grease Pencil
// keys), the Grease Pencil ones. When only F-curve keys were copied, the Grease Pencil clipboard is CLEARED, so the next
// Ctrl+V does not paste both (anim_keys_copy already replaces the F-Curve one). Nothing selected: the Grease Pencil
// clipboard stays. Returns how many keys were copied (both kinds).
int gp_anim_copy_editor(Scene* s, const AnimFilter* f, bool graph);
// Releases every reference (app shutdown, a new file, the tests before counting gp_debug_live_drawings).
void gp_anim_clipboard_clear(void);
// Ctrl+V (Blender's defaults, read in P0: action.paste offset 'START', merge 'MIX'): the earliest copied key lands on
// `frame`, the others keep their distance; a key already on a target frame is replaced, the rest of the layer stays.
// Blender 4.5.2's matching (P0, run headless in the Dope Sheet's Grease Pencil mode): only SELECTED, unlocked layer
// channels receive; a clipboard of ONE layer goes into each of them whatever its name (not into the same-name layer
// when that one isn't selected); with TWO or more, each receives the copied layer of ITS name (the object does not
// matter) and the rest is skipped; no selected channel: nothing. (A layer without any key did not receive.)
// Tlender has no layer-channel selection; the active layer stands for it (a click on a channel in Blender selects it
// alone and makes it active). So, among the shown objects: ONE copied layer goes to the active layer of the active
// object (when it is a shown Grease Pencil object, unlocked); with TWO or more, per copied layer, the layer with that
// name in the object it came from (same object name, else same uid), else in the active object; not locked [that one
// object only is Tlender's choice, so two characters with a "Lines" layer don't both receive]. Layers that match
// nothing are skipped and counted in *skipped (may be NULL: the status bar says it).
// Selection: Blender 4.5.2 leaves the pasted GP keys unselected and the selection as it was (P0): so does this.
// Returns how many were pasted.
// `flipped` (Ctrl+Shift+V) pastes like Ctrl+V: drawings have no mirrored value. One undo step by the caller.
int gp_anim_paste(Scene* s, const AnimFilter* f, int frame, int* skipped);

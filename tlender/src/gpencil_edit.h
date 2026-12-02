// Grease Pencil Edit Mode by WHOLE strokes (Onda 4, slices M1-M4 of notas-dev/grease-pencil.md "Onda 4: contratos"): the
// minimum of Blender 4.5's Edit Mode with the selection mode Stroke (its key 2): select strokes (click, box, all), move /
// rotate / scale them (G / R / S with the viewport's modal: constraints, typed values, snapping as for objects), delete,
// duplicate, set their material, copy / paste. Point and segment selection, extrude, proportional editing, multiframe,
// several objects at once, curve handles, sculpt: out.
//
// Mode (slice M1 adds it, with every MODE_COUNT-sized table: app.c labels, app_report.c names, ui.c mode_names /
// mode_icons, ui_overlays.c names / icons, app_smoke.c's walk, test_docs.c):
//   view3d.h: MODE_EDIT_GPENCIL right after MODE_PAINT_GPENCIL, before MODE_COUNT (label "Modo Edição", ICON_EDIT_MODE).
//   A separate mode, not MODE_EDIT: the many `mode == MODE_EDIT` paths of the meshes / armatures / curves never see it.
//   Tab on an OBJ_GPENCIL object toggles Object Mode <-> MODE_EDIT_GPENCIL (gpx_no_edit_msgid goes; Blender's Tab), from
//   Draw Mode too (Blender: Tab in Draw Mode goes to Edit Mode). Ctrl+Tab stays the mode pie.
// Keys (Blender 4.5.2 "Grease Pencil Edit Mode" / "Grease Pencil Selection" / the generic select and transform keys;
// slice M1 adds the context and the actions, keymap.h, with keymap.c's sculpt_replaces taking KMC_GPENCIL_EDIT too, so
// its chords win over KMC_VIEW3D's in that mode, and the Blender profile re-exported (profiles-export)):
//   KMC_GPENCIL_EDIT,  // 3D viewport, Grease Pencil Edit Mode            (before KMC_COUNT, at the end)
//   X(GPE_DUPLICATE,    KMC_GPENCIL_EDIT, "Grease Pencil: duplicar traços", "Shift+D", "")
//   X(GPE_COPY,         KMC_GPENCIL_EDIT, "Grease Pencil: copiar traços",   "Ctrl+C", "")    (slice M4)
//   X(GPE_PASTE,        KMC_GPENCIL_EDIT, "Grease Pencil: colar traços",    "Ctrl+V", "")    (slice M4)
//   X(GPE_DELETE_MENU,  KMC_GPENCIL_EDIT, "Grease Pencil: menu Excluir",    "X", "Delete")
//   X(GPE_INTERPOLATE,  KMC_GPENCIL_EDIT, "Grease Pencil: interpolar",      "Ctrl+E", "")    (slice I1, use_selection)
//   X(GPE_INTERP_SEQ,   KMC_GPENCIL_EDIT, "Grease Pencil: interpolar sequência", "Ctrl+Shift+E", "") (slice I2)
//   The generic ones keep working (input.c's MODE_EDIT_GPENCIL branch calls app_gpencil_edit_keys): Tab, G / R / S,
//   A (select all), Alt+A (deselect), Ctrl+I (invert), B (box), I / Shift+I (the key menu and blank key as in Draw Mode),
//   Y (layer menu). LMB: click selects (Shift toggles), click on nothing deselects all; LMB drag from nothing: the box
//   (Blender's default Select Box tool; Shift adds, Ctrl removes). Keys 1 / 3 (Point / Segment): status "Só traços
//   inteiros nesta versão".
//   X / Delete: Blender's delete menu reduced to "Excluir traços" and "Excluir quadro ativo" (gpx_delete_key).
// Material (Blender's Material panel in Edit Mode: Assign / Select / Deselect under the slot list; ui_gpencil.c) and the
// right-button menu: Duplicar, Excluir, Atribuir material, Selecionar tudo.
// Touch (Tlender Mobile): a tap selects (the touch bar's Shift toggles), a drag from nothing is the box, two fingers
// navigate; the Edit Mode touch bar keeps G, R, S, X, A and adds Duplicar (Shift+D).
//
// Which strokes: those of the edited object (the active one) shown at the scene frame on every VISIBLE and UNLOCKED layer
// (Blender's editable drawings; locked layers can't be selected). Selection = GpDrawing.sel (gpencil.h): changing it
// goes through gp_frame_drawing_sel_mutable (no block cloned, no revision, no GPU upload); content changes through
// gp_frame_drawing_mutable as everywhere.
// Undo: ONE step per action, pushed by the app: "Selecionar" (click, box, all / none / invert: Blender's select
// operators are undoable), "Mover" / "Rotacionar" / "Escalar" on confirm, "Excluir traços", "Duplicar" (duplicate + its
// move, also when the move is cancelled), "Atribuir material", "Colar". undo_apply cancels a running transform first.
// Memory: GpEditXform owns its GpUndo copy (gp_edit_xform_end frees it); the stroke clipboard (slice M4) is a module
// global of gpencil_edit.c holding one drawing reference (gp_edit_clipboard_clear: app shutdown, the tests). Main thread.
#pragma once
#include <stdbool.h>

#include "gpencil.h"
#include "gpencil_undo.h"
#include "math3d.h"

struct Scene;
struct View3D;

typedef struct GpStrokeRef {
    int layer, frame_index, stroke; // the layer, its keyframe shown at the frame, the drawing's stroke index
} GpStrokeRef;
typedef enum GpSelOp { GP_SEL_SET = 0, GP_SEL_ADD, GP_SEL_SUB, GP_SEL_TOGGLE } GpSelOp;

// --- Selection (slice M1) ------------------------------------------------------------------------------------------------
// The nearest editable stroke to (mx, my) UI px within max_px (its segments with their radius, as gp_pick_px; boxes
// rejected first); ties go to the one drawn last (the top). False when none.
bool gp_edit_pick(const struct Scene* s, int object, const struct View3D* v, int frame, float mx, float my, float max_px,
                  GpStrokeRef* out);
// Click (Blender's select with deselect_all): SET selects the hit alone, and a click on nothing deselects all; TOGGLE
// (Shift) flips the hit. Returns how many flags changed (0: no undo step).
int gp_edit_select_pick(struct Scene* s, int object, const struct View3D* v, int frame, float mx, float my, float max_px,
                        int op);
// Box (UI px, any corner order): a stroke with ANY point projected inside (Blender's Stroke selection mode). SET replaces,
// ADD (Shift), SUB (Ctrl). A stroke box fully inside selects without walking its points; one fully outside is skipped.
// Returns how many flags changed.
int gp_edit_select_box(struct Scene* s, int object, const struct View3D* v, int frame, float x0, float y0, float x1,
                       float y1, int op);
int gp_edit_select_all(struct Scene* s, int object, int frame, int action); // 0 select, 1 deselect, 2 invert; changed
int gp_edit_selected_count(const struct Scene* s, int object, int frame);
// Blender's Median Point pivot: the mean of the selected strokes' points, world space. False with nothing selected.
bool gp_edit_selection_center(const struct Scene* s, int object, int frame, vec3* world);
// Strokes of the material slot `mat` selected (select true) or deselected (Blender's Select / Deselect buttons).
int gp_edit_select_material(struct Scene* s, int object, int frame, int mat, bool select);

// --- Transform (slice M2) --------------------------------------------------------------------------------------------------
// G / R / S of the selection: the app starts view3d_modal_begin with the pivot from gp_edit_selection_center (as for
// objects), and every frame passes the world transform the modal computes (view3d_modal_xf: p -> c + lin (p - c) +
// delta, as a 4x4 affine). Every set starts again from the snapshot's points (as GpKeyDrag), so the result never drifts:
// each selected stroke's points p (object space) become inv(M) * xf * M * p (M: the object's world
// matrix); radius and opacity unchanged [inference: Blender's S in Edit Mode keeps the thickness; Alt+S, its
// radius, is out]. Only the blocks of selected strokes are cloned (gp_drawing_stroke_mut): unselected blocks keep
// their caches and GPU entries.
typedef struct GpEditXform {
    GpUndo before;       // the data as G / R / S began (drawings shared; owned)
    int object, frame;
    bool active;         // false: nothing selected (or no memory): set does nothing
    mat4 last;           // the transform the data holds (valid while moved): the same one again changes nothing, so a
    bool moved;          //   still mouse renews no revision and uploads nothing
} GpEditXform;
// The modal's current transform as the 4x4 affine gp_edit_xform_set takes: p -> c + lin (p - c) + delta, c = v->pivot
// (view3d_modal_xf). Exactly the identity while nothing moved.
mat4 gp_edit_modal_xf(const struct View3D* v);
bool gp_edit_xform_begin(GpEditXform* x, struct Scene* s, int object, int frame); // into a zeroed / ended one
bool gp_edit_xform_set(GpEditXform* x, struct Scene* s, const mat4* world_xf);    // false without memory (restored)
// begin is false also for an object whose matrix has no inverse (a zero scale). The identity puts the snapshot's own
// drawings back (bit for bit, nothing to upload).
// keep: confirm (the data stays as the last set); false: cancel (restored). Frees the snapshot.
void gp_edit_xform_end(GpEditXform* x, struct Scene* s, bool keep);

// --- Delete, duplicate, material (slice M3) ------------------------------------------------------------------------------
int gp_edit_delete_selected(struct Scene* s, int object, int frame);   // gp_drawing_remove_strokes per drawing; how many
// Blender's duplicate_move (Shift+D): every selected stroke copied (gp_drawing_append_stroke: same settings and points)
// at the end of its drawing; the copies selected, the originals deselected. The app then starts G (gp_edit_xform_begin
// AFTER this call), and pushes "Duplicar" when it ends either way. How many copies, -1 without memory (unchanged).
int gp_edit_duplicate_selected(struct Scene* s, int object, int frame);
// Material panel's Assign: the selected strokes take material slot mat (0 .. slot count - 1). How many changed.
int gp_edit_set_material_selected(struct Scene* s, int object, int frame, int mat);

// --- Copy / paste of strokes (slice M4, optional) ---------------------------------------------------------------------------
// Ctrl+C: the selected strokes, their points moved to WORLD space, into the clipboard (one GpDrawing it owns; each
// stroke keeps the Scene material index of its slot). How many (0 leaves the clipboard as it was).
int gp_edit_copy(const struct Scene* s, int object, int frame);
// Ctrl+V: into the active layer of `object` at frame (gp_frame_for_drawing: autokey / additive as the pencil), points back
// to the object's space, each material the slot holding the same Scene material (none: the active slot); the pasted
// selected, the rest deselected. How many, -1 refused or without memory (*why: GpRefusal). Ctrl+Shift+V (paste on back)
// is out.
int gp_edit_paste(struct Scene* s, int object, int frame, bool autokey, bool additive, int* why);
bool gp_edit_clipboard_empty(void);
void gp_edit_clipboard_clear(void);

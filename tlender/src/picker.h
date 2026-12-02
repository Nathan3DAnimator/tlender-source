// The character picker's layout (no UI; ui_rig.c draws and edits it): the rigger's buttons on an armature
// (Armature.picker, .tlend v26), each selecting one bone or several, in a front (X/Z) and a side (Y/Z) view, with a
// shape, a size, a color and a label. Without a layout the picker lays the bones out by itself (picker_auto_layout:
// a generated rig's controls at Bone.picker, other rigs' bones where they are); editing starts from that.
#pragma once
#include <stdbool.h>

#include "armature.h"

// The buttons a view shows: front (x = armature X, y = Z) or side (x = armature Y, y = Z).
enum { PICKER_FRONT = 0, PICKER_SIDE = 1, PICKER_VIEWS };

const char* picker_shape_name(int shape); // msgid

// Bones of a button ('\n' between the names): count, the i-th (out: TL_BONE_NAME_LEN), whether it has one, add one
// (false when it doesn't fit or is already there), remove the i-th, set all.
int picker_button_bone_count(const PickerButton* p);
bool picker_button_bone(const PickerButton* p, int i, char* out);
bool picker_button_has_bone(const PickerButton* p, const char* name);
bool picker_button_add_bone(PickerButton* p, const char* name);
void picker_button_remove_bone(PickerButton* p, int i);
void picker_button_clear_bones(PickerButton* p);

// A new button (selected bones aside): its index, -1 without memory. Its color comes from its first bone until set.
int picker_add(Armature* a, int view, float x, float y, float w, float h, int shape);
void picker_remove(Armature* a, int i);
int picker_remove_selected(Armature* a);
void picker_clear(Armature* a); // back to the automatic layout
bool picker_copy(Armature* dst, const Armature* src); // dst->picker is overwritten (armature_copy)
void picker_free(Armature* a);

// The automatic layout as buttons (both views), what the picker shows of a rig without one; the grid size too.
void picker_auto_layout(Armature* a);
// The extent of a view's buttons: false when it has none.
bool picker_bounds(const Armature* a, int view, float* x0, float* y0, float* x1, float* y1);
// The topmost button of a view under a point, -1.
int picker_hit(const Armature* a, int view, float x, float y);

// Editing the selected buttons (of one view):
// mirror L <-> R: each one whose bones have mirrored names writes its counterpart (the mirrored bones, X negated in
// the front view, the same place from the side), made when missing; the count written.
int picker_mirror_selected(Armature* a, int view);
typedef enum PickerAlign { PALIGN_LEFT = 0, PALIGN_CENTER_X, PALIGN_RIGHT, PALIGN_TOP, PALIGN_CENTER_Y, PALIGN_BOTTOM } PickerAlign;
int picker_align_selected(Armature* a, int view, int mode); // the count moved
int picker_distribute_selected(Armature* a, int view, bool vertical); // even gaps between the centers; needs 3
// Selection: one button (extend toggles), a box (extend adds), all / none; select the buttons of the selected bones.
void picker_select(Armature* a, int i, bool extend);
void picker_select_box(Armature* a, int view, float x0, float y0, float x1, float y1, bool extend);
void picker_select_all(Armature* a, int view, bool select);
int picker_selected_count(const Armature* a, int view);
// Copies of the selected buttons moved by (dx, dy); the copies end up selected. The count.
int picker_duplicate_selected(Armature* a, int view, float dx, float dy);
// A grid snap of a value (grid <= 0: unchanged).
float picker_snap(float v, float grid);
// Bones renamed or mirrored names (armature_rename_bone calls it).
void picker_bone_renamed(Armature* a, const char* from, const char* to);

// The character's silhouette behind the picker (picker_sil.c): the meshes the armature object deforms or parents, at
// rest, in the armature's space (a view's units), rasterized `rows` cells tall; runs of covered cells per row (spans:
// row, first and last cell, 3 ints each). picker_sil_key changes with the meshes and the objects' matrices (the UI
// keeps the last silhouette until it does).
typedef struct PickerSil {
    uint64_t key;
    float u0, v0, cell; // the grid's corner (layout units) and cell size
    int rows, cols;
    int* spans;
    int nspan;
} PickerSil;
struct Scene;
uint64_t picker_sil_key(const struct Scene* s, int armature_obj);
bool picker_sil_build(const struct Scene* s, int armature_obj, int view, int rows, PickerSil* out);
void picker_sil_free(PickerSil* p);

// Edit mode: element picking and box selection on the edited mesh.
#pragma once
#include <stdbool.h>

#include "scene.h"
#include "view3d.h"

// SELOP_TOGGLE: what is inside the region changes state (Maya's Shift + drag); the box, the circle and the lasso
typedef enum SelectOp { SELOP_SET = 0, SELOP_ADD, SELOP_SUB, SELOP_TOGGLE } SelectOp;

// Element under the mouse for the select mode (vertex, edge or face index), or -1.
int edit_pick(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my);
// The same with how near the hit is: pixels to the vertex / edge, the distance from the eye to the face (multi-object Edit
// Mode: the object with the nearest element takes the click). edit_pick_distance: FLT_MAX without a hit.
int edit_pick_ex(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my, float* dist);
float edit_pick_distance(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my);
// Click selection. toggle=true (Shift) flips the element instead of replacing the selection.
void edit_click_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float mx, float my, bool toggle);
// Selects visible elements inside the screen rectangle.
void edit_box_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float x0, float y0, float x1, float y1,
                     SelectOp op);
// The selection keeps a visibility buffer of the edited mesh (depth of its triangles in the view, rebuilt when the view or
// the mesh change); edit_vis_free releases it.
void edit_vis_free(void);
// Object mode: selects visible objects whose origin lies inside the rectangle.
void object_box_select(const View3D* v, Scene* s, float x0, float y0, float x1, float y1, SelectOp op);

// Bones of an armature object (posed, or the rest joints in Edit Mode). bone_pick returns the bone under the mouse
// (within tol px; joints first in Edit Mode) or -1, with *part 0 for the body, 1 the head, 2 the tail.
// Hits count anywhere on the drawn shape (octahedron or joint sphere) plus tol.
int bone_pick(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol, int* part);
// Every bone under the mouse (at most max, one entry each with its part), best first: joints, then the closest shapes,
// the nearest to the eye among overlapping ones. Repeated clicks cycle through them.
int bone_pick_all(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol,
                  int* bones, int* parts, int max);
// Same, with the depth along the view of each hit point (the nearest point of the shape under the mouse).
// The bones that can't be selected (Selectable off) aren't hits.
int bone_pick_all_ex(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol,
                     int* bones, int* parts, float* depths, int max);
// Same with every shown bone, the unselectable ones too (picking the armature object in Object Mode by its bones).
int bone_pick_all_shown(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my,
                        float tol, int* bones, int* parts, float* depths, int max);
// Click: the bone (or joint) alone and active; extend (Shift) toggles it. Returns true on a hit.
bool bone_click_select(const Scene* s, const View3D* v, const Object* o, Armature* a, bool edit, float mx, float my, bool extend, float tol);
// The selection a click on bone b (part as bone_pick gives it; b -1: empty space) makes.
bool bone_select_hit(Armature* a, int b, int part, bool edit, bool extend);
// The bones' selection and the active bone as one number: a click or box that changes it is an undo step (Blender's
// Select), so undoing the next operation keeps that selection.
uint64_t bone_selection_key(const Armature* a);
void bone_box_select(const View3D* v, const Object* o, Armature* a, bool edit, float x0, float y0, float x1, float y1,
                     SelectOp op);
// Circle selection (C, Blender's view3d.select_circle): what a box over the circle would take, inside the circle; the
// edges it touches (either end); in Pose Mode the bones whose body crosses it. SELOP_ADD paints, SELOP_SUB erases.
void edit_circle_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float cx, float cy, float r, SelectOp op);
void object_circle_select(const View3D* v, Scene* s, float cx, float cy, float r, SelectOp op);
// The lasso (Blender's view3d.select_lasso): what is inside the closed polygon pts (screen pixels, 3 points or more),
// with the box's rules (edges with both ends inside, faces by their center, bones by a joint).
bool edit_point_in_lasso(const float (*pts)[2], int n, float x, float y);
void edit_lasso_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, const float (*pts)[2], int n, SelectOp op);
void object_lasso_select(const View3D* v, Scene* s, const float (*pts)[2], int n, SelectOp op);
void bone_lasso_select(const View3D* v, const Object* o, Armature* a, bool edit, const float (*pts)[2], int n, SelectOp op);
void bone_circle_select(const View3D* v, const Object* o, Armature* a, bool edit, float cx, float cy, float r, SelectOp op);

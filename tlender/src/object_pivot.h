// Rotate and scale pivots apart from the origin (plan item MI31; Maya's rotatePivot / scalePivot, Cinema 4D's Axis
// when the origin must stay). Pure scene operations: the caller pushes the undo step.
//
// An object with pivots has the local matrix (column vectors, applied right to left):
//   T(loc) * T(rp + rpt) * R * T(-rp) * T(sp + spt) * S * T(-sp)
// rp / sp: the rotate / scale pivot in the object's own space; rpt / spt: the translations that keep the object
// where it was when a pivot moved (Maya's rotatePivotTranslate / scalePivotTranslate). With the four at zero (every
// object until a pivot is set) this is mat4_trs(loc, rot, scale) exactly, so nothing about an object without pivots
// changes: its matrix, the transform, the file.
#pragma once
#include <stdbool.h>

#include "scene.h"

enum { OBJ_PIVOT_ROTATE = 1, OBJ_PIVOT_SCALE = 2, OBJ_PIVOT_BOTH = 3 };

// Where a pivot is, in the parent's space (rotation: loc + rp + rpt, which no rotation or scale moves; scale: the point
// sp after the scale part and the rotation) and in the world.
vec3 object_pivot_local(const Object* o, int which);
vec3 object_pivot_world(const Object* o, int which);
// Puts the pivot(s) at a world point without moving the object (the translations take the difference). False when
// the object's scale or parent can't be inverted (nothing changes then).
bool object_pivot_set_world(Object* o, int which, vec3 world);
// Bake Pivot: the pivot translations go into the location (rpt = spt = 0); nothing moves, the pivots stay where they
// are in the world. (Maya's Bake Pivot also bakes a pivot orientation, which Tlender's pivots don't have.)
void object_pivot_bake(Object* o);
// The pivots back on the origin (rp = rpt = sp = spt = 0) with the same matrix: the location takes their effect.
void object_pivot_clear(Object* o);

// The operators on the selected objects; each returns how many changed.
// Center Pivot (Maya's): both pivots at the center of the bounding box of the object's evaluated geometry; the origin
// and the geometry stay. *skipped (may be NULL): selected objects without geometry.
int object_center_pivot(Scene* s, int* skipped);
int object_bake_pivot(Scene* s);
// Reset Pivot: both pivots back on the origin, the object staying where it is.
int object_reset_pivot(Scene* s);

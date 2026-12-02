// The Lattice object (plan item M7b): the cage the Lattice modifier deforms by. Here it is a mesh object whose
// vertices are the control points, U x V x W of them, joined by loose edges (so it draws as a wire cage, never
// renders, and its points are moved in the mesh's own Edit Mode); Object.lattice_u / v / w hold the resolution and
// Object.lattice_interp the interpolation. At rest the points fill the unit cube around the object's origin, as
// Blender's lattice: the object's scale sizes the cage.
#pragma once
#include <stdbool.h>

#include "scene.h"

#define LATTICE_MAX_POINTS 64 // per axis, Blender's limit

static inline bool object_is_lattice(const Object* o) { return o && o->type == OBJ_MESH && o->lattice_u > 0; }
// For a writer's choice of the object's kind before it looks at the mesh: a lattice that has a mesh.
static inline bool lattice_object_valid_mesh(const Object* o) { return object_is_lattice(o) && o->mesh >= 0; }
// The cage's points at rest and the loose edges between neighbours into an empty mesh (rebuilt).
void lattice_build_mesh(Mesh* m, int nu, int nv, int nw);
// A 2 x 2 x 2 lattice named "Lattice" at `at` (B-spline interpolation, Blender's default); selected. -1 without memory.
int lattice_object_add(Scene* s, vec3 at);
// Another resolution: the cage goes back to rest with the new points. False for what is not a lattice, a mesh with
// other users, vertex groups or shape keys.
bool lattice_object_resize(Scene* s, int object, int nu, int nv, int nw);
// A lattice around an object: at the centre of its mesh's bounds, turned and sized to hold it (10% larger). -1 for
// what has no mesh.
int lattice_object_add_around(Scene* s, int object);
// True when the cage still has its resolution's point count (a deleted point leaves the modifier doing nothing).
bool lattice_object_valid(const Scene* s, const Object* o);

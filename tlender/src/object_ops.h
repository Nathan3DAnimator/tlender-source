// Object Mode operators on the selection (plan item M7a), like Blender's: Apply (Object > Apply), Set Origin, Select
// Random and Select Mirror. Pure scene operations: the caller pushes the undo step and tells the user.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

// --- Apply (Blender's object.transform_apply) ------------------------------------------------------------------
// The chosen parts of each selected object's transform go into its mesh (vertices and shape keys) and are reset on
// the object (location 0, rotation 0, scale 1). Nothing moves in the world: the parts left on the object keep their
// effect, the children stay where they are (their parent inverse takes the difference, as Blender's), and a mirror
// (negative scale) flips the faces so the normals keep pointing out.
enum { OBJ_APPLY_LOC = 1, OBJ_APPLY_ROT = 2, OBJ_APPLY_SCALE = 4, OBJ_APPLY_ROT_SCALE = 6, OBJ_APPLY_ALL = 7 };
// Returns how many objects changed. *skipped (may be NULL): selected objects left as they were, a mesh or a curve
// with other users (Blender refuses those too) or an object that is neither. A curve: its points and handles take
// the transform, the radius of the points and the extrude, bevel depth and offset follow the size of the scale.
int object_apply_transform(Scene* s, int parts, int* skipped);

// --- Set Origin (Blender's object.origin_set) -------------------------------------------------------------------
typedef enum ObjOriginMode {
    OBJ_ORIGIN_GEOMETRY_TO_ORIGIN = 0, // the mesh moves so its center is on the object's origin (the object stays)
    OBJ_ORIGIN_TO_GEOMETRY,            // the origin goes to the mesh's center (the mesh stays where it is in the world)
    OBJ_ORIGIN_TO_CURSOR,              // the origin goes to the 3D cursor
    OBJ_ORIGIN_TO_MASS_SURFACE,        // to the center of mass of the surface (area weighted)
    OBJ_ORIGIN_TO_MASS_VOLUME,         // to the center of mass of the volume (a closed mesh; else as the surface)
    OBJ_ORIGIN_MODE_COUNT
} ObjOriginMode;
typedef enum ObjOriginCenter { OBJ_CENTER_MEDIAN = 0, OBJ_CENTER_BOUNDS } ObjOriginCenter; // of the first two modes
// Returns how many objects changed; *skipped as in object_apply_transform. Children stay where they are.
int object_set_origin(Scene* s, int mode, int center, int* skipped);

// --- Separate (Blender's mesh.separate, P in Edit Mode) -------------------------------------------------------------
// The faces of a mesh object split into new objects by mode (SeparateMode, mesh_ops.h): the selected faces (one new
// object), or every material slot / connected piece but the first. Each new object is a copy of the source's (place,
// parent, material slots; not its modifiers) with a mesh of its own, added unselected; the source keeps the rest.
// The caller checks the mesh may change (a shared one changes for every user). The objects and meshes arrays may move.
// made (may be NULL): the new objects' indices, up to cap. Returns how many objects were made (fewer than parts - 1
// only without memory: the faces left stay in the source); 0: nothing to separate; -1: no memory, nothing changed.
int object_separate(Scene* s, int index, int mode, int* made, int cap);

// Affect Only Origins (Blender's transform option, Maya's edit pivot): the object was moved, rotated or scaled from
// `before` (its local matrix then, mat4_trs of loc / rot / scale) to what it has now; the mesh takes the difference
// and stays where it was in the world, so only the origin went. Children stay too. False for what is not a mesh
// alone on its data (left as moved).
bool object_origin_follow(Scene* s, int index, mat4 before);

// The center of a mesh in its own space, for the tests and the operators.
vec3 mesh_center_median(const Mesh* m);
vec3 mesh_center_bounds(const Mesh* m);
vec3 mesh_center_surface(const Mesh* m);
vec3 mesh_center_volume(const Mesh* m);
// The center of a curve in its own space: over its control points and, in Bezier splines, their handles.
vec3 curve_center_median(const struct Curve* cu);
vec3 curve_center_bounds(const struct Curve* cu);

// --- Group / Ungroup (Maya's) ---------------------------------------------------------------------------------------
// Group: an empty named "Group" (in Maya's naming, "group1") at the world's origin becomes the parent of the selected
// objects (the ones whose parent is selected too go with it); nothing moves; the group becomes the selection.
// Returns its index, -1 with nothing selected.
int object_group(Scene* s);
// The Outliner without collections (plan item MI14, Maya's): every object of the scene in one list, the cameras
// first, then the others, each kind in the scene's order. roots_only: only the objects without a parent (their
// children are listed under them). Returns the count; out may be NULL to count.
int object_outliner_flat(const Scene* s, bool roots_only, int* out, int cap);
// A drag in the Outliner: child goes under target (keeping where it is in the world), and with it the other selected
// objects when child is selected; target -1 clears their parents. Returns how many changed; *cycle (may be NULL)
// says one of them was refused because the parenting would loop.
int object_reparent_drag(Scene* s, int child, int target, bool* cycle);
// Ungroup: each selected empty that has children is removed; its children stay where they are in the world, under the
// group's own parent when it had one, and become the selection. Returns how many groups were removed.
int object_ungroup(Scene* s);

// --- Selection ----------------------------------------------------------------------------------------------------
// Select Random (Blender's object.select_random): each visible object is selected (or deselected) with the chance
// `ratio` (0..1); the same seed gives the same objects. Returns how many changed. The sequence is Tlender's own (not
// Blender's random numbers).
int object_select_random(Scene* s, float ratio, uint32_t seed, bool select);
// Select Mirror (Blender's object.select_mirror): the objects named as the mirror of the selected ones ("sword.L" <->
// "sword.R") become the selection (extend: added to it); the active one follows its mirror. Returns how many
// mirrors were found.
int object_select_mirror(Scene* s, bool extend);

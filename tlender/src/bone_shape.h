// Custom bone shapes (Blender's custom shapes): in Pose and Object Mode a bone may draw an object in its place, a
// mesh's edges (and faces, unless the bone's Wireframe is on) or an empty's axes, at bone_shape_matrix (armature.h).
// The shape object is found by name (Bone.shape_object) and draws even when it is hidden, as in Blender. The viewport
// (renderer.c) and bone picking (edit.c) use this; the built-in control shapes stay in bone_shape_lines.
#pragma once
#include <stdbool.h>

#include "scene.h"
#include "view3d.h"

// The object each bone of a draws as its custom shape (a mesh or an empty object; -1: none), into out (bone_count
// entries). False when no bone names one (out is then left as it was). One pass over the objects, by a name hash.
bool bone_shape_resolve(const Scene* s, const Armature* a, int* out);
// The custom shape object of one bone (-1).
int bone_shape_object(const Scene* s, const Armature* a, int b);
// The object can be a custom shape: a mesh or an empty.
bool bone_shape_object_ok(const Scene* s, const Object* o);
// Custom shapes stand in for the bones in this mode (Pose and Object Mode with the armature's Shapes overlay on).
static inline bool bone_shapes_shown(const Armature* a, bool edit) { return !edit && a->show_shapes; }

// Picking a custom shape drawn with world (object matrix times bone_shape_matrix): the distance in pixels from the mouse
// to its nearest line (0 inside a face when solid) and the depth along the view of that point. False when nothing of
// it is on screen.
bool bone_shape_pick(const Scene* s, const View3D* v, mat4 world, const Object* shape, bool solid, float mx, float my,
                     float* dist, float* depth);

// Mirrors the custom shape object name of a bone (".L" <-> ".R" through bone_mirror_name) when such an object exists;
// otherwise the name stays.
void bone_shape_mirror_object(const Scene* s, char* name, size_t cap);
// Upkeep: an object was renamed (bones naming it follow) or removed (they lose the shape).
void bone_shapes_object_renamed(Scene* s, const char* from, const char* to);
void bone_shapes_object_removed(Scene* s, const char* name);

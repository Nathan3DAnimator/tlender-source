// Shift+D in the modes and editors that duplicate in place (Blender's *.duplicate operators), without UI: the copies
// become the selection and the caller starts its move (Esc cancels the move only, the copies stay, as in Blender).
// Object duplicates are in scene.h (scene_duplicate_selected_ex), the copy/paste buffers in clipboard.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "mesh.h"
#include "scene.h"

// Edit Mode of a mesh (Blender's mesh.duplicate): every selected vertex, the faces whose vertices are all selected,
// the selected edges outside them (as loose edges) and the selected loose edges, with UVs, material slots, smooth
// flags, weights, seams and sharp edges. The copies become the selection (the originals are deselected). Rebuilt.
// Linear in the mesh size. Returns the number of vertices added (0: nothing selected).
uint32_t mesh_duplicate_selected(Mesh* m);

// Edit Mode of an armature (Blender's armature.duplicate): the selected visible bones, named "Bone.001" (pairs of
// selected mirrors "X.L"/"X.R" get matching numbers, so X-Axis Mirror keeps moving them together); a copy's parent is
// the copy of its parent, else the same parent unconnected; constraints aimed at duplicated bones of the armature
// aim at their copies. The copies become the selection and the copy of the active bone the active one. Returns the
// number of bones added.
int armature_duplicate_selected(Armature* a);

// Timeline markers (Blender's marker.duplicate): the selected ones, at the same frames; the copies become the
// selection. Returns how many.
int scene_markers_duplicate_selected(Scene* s);

// Constraint panels (Blender's constraint.copy, Shift+D over the panel): a copy of constraint index right after it,
// named "IK.001". Returns its index, -1 when the stack is full.
int bone_constraint_duplicate(Bone* b, int index);
// Copy to Selected: c appended to dst's stack (unique name). Returns its index, -1 when full.
int bone_constraint_copy_to(Bone* dst, const BoneConstraint* c);

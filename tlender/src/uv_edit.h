// UV Editor operations on the corners (loops) of the faces it shows: picking, selection, pins and the small tools
// (mirror, rotate, align, weld). Pure data, no UI. Selection is "sticky" as in Blender's Shared Location: the corners
// of one vertex at the same UV select (and so move) together. The UV selection is MESH_LOOP_UV_SELECT on each loop.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

typedef enum UvSelectMode { UVSEL_VERTEX = 0, UVSEL_EDGE, UVSEL_FACE, UVSEL_ISLAND, UVSEL_COUNT } UvSelectMode;

// Faces the editor shows: in Edit Mode the selected faces (Blender with UV Sync Selection off), all_faces: every one.
// out has face_count entries. Returns how many.
uint32_t uvedit_visible_faces(const Mesh* m, bool all_faces, bool* out);

// Picking in UV units (max_dist: the pick radius, also in UV units). UINT32_MAX when nothing is near.
uint32_t uvedit_nearest_loop(const Mesh* m, const bool* vis, float u, float v, float max_dist);
uint32_t uvedit_nearest_edge(const Mesh* m, const bool* vis, float u, float v, float max_dist); // loop that starts it
uint32_t uvedit_face_at(const Mesh* m, const bool* vis, float u, float v);                         // face

static inline bool uvedit_loop_selected(const Mesh* m, uint32_t l) { return (m->lflag[l] & MESH_LOOP_UV_SELECT) != 0; }
bool uvedit_face_selected(const Mesh* m, uint32_t f); // every corner selected

// Selection (sticky). Each returns nothing; the caller bumps the overlay / records undo.
void uvedit_select_all(Mesh* m, const bool* vis, int action); // 0 select, 1 deselect, 2 invert
void uvedit_select_loop(Mesh* m, const bool* vis, uint32_t l, bool select);
void uvedit_select_edge(Mesh* m, const bool* vis, uint32_t l, bool select);
void uvedit_select_face(Mesh* m, const bool* vis, uint32_t f, bool select);
void uvedit_select_island(Mesh* m, const bool* vis, uint32_t f, bool select);
void uvedit_select_linked(Mesh* m, const bool* vis); // whole islands of what is selected
// Select Pinned (Blender's uv.select_pinned, Shift+P): the pinned corners of the visible faces join the selection.
// Returns how many were pinned.
uint32_t uvedit_select_pinned(Mesh* m, const bool* vis);
// Box in UV units: vertex and edge modes take the corners inside; face and island modes the faces whose center is.
uint32_t uvedit_select_box(Mesh* m, const bool* vis, int mode, float u0, float v0, float u1, float v1, bool select);

// Selected corners of the visible faces (malloc'd list, NULL when none) and their bounds.
uint32_t uvedit_selected_loops(const Mesh* m, const bool* vis, uint32_t** out);
bool uvedit_selection_bounds(const Mesh* m, const bool* vis, float lo[2], float hi[2]);
bool uvedit_bounds(const Mesh* m, const bool* vis, float lo[2], float hi[2]); // every visible corner

// Tools on the selected corners (around the selection's bounds center). Return how many corners changed.
uint32_t uvedit_set_pin(Mesh* m, const bool* vis, bool pin);
uint32_t uvedit_mirror(Mesh* m, const bool* vis, int axis);    // 0: U (left-right), 1: V
uint32_t uvedit_rotate90(Mesh* m, const bool* vis, bool ccw);
uint32_t uvedit_align(Mesh* m, const bool* vis, int axis);     // 0: same U (a vertical line), 1: same V
uint32_t uvedit_weld(Mesh* m, const bool* vis);                // all to their average point
// Mark / Clear Seam (Blender's uv.mark_seam): the mesh edges of the UV edges whose two corners are selected (in the
// visible faces). Returns how many edges changed.
uint32_t uvedit_mark_seams(Mesh* m, const bool* vis, bool seam);
// Moves, turns and scales the given corners from their original UVs (orig) around pivot: the modal transform.
// rot in radians, scale per axis.
void uvedit_transform(Mesh* m, const uint32_t* loops, const float (*orig)[2], uint32_t n, const float pivot[2],
                      const float delta[2], float rot, const float scale[2]);
// The UV Editor's pivot point (PivotPoint: Bounding Box Center, Median Point, Individual Origins): per corner the
// center it turns and scales about (Individual Origins: the median of its UV island, the corners joined through their
// faces and shared UV points; medians count each UV point once); common: the center the mouse turns about (the median
// for Individual Origins). False without memory.
bool uvedit_pivots(const Mesh* m, const uint32_t* loops, uint32_t n, int pivot, float (*centers)[2], float common[2]);
// uvedit_transform about a center per corner.
void uvedit_transform_each(Mesh* m, const uint32_t* loops, const float (*orig)[2], uint32_t n, const float (*centers)[2],
                           const float delta[2], float rot, const float scale[2]);

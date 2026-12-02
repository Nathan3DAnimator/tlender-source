// Loop selection on the edited mesh, as Blender's BMesh walkers and operators: edge loops (BMW_EDGELOOP: through
// vertices of 4 edges, along boundaries, around an n-gon "hub"), edge rings (BMW_EDGERING, across quads and even
// n-gons), face loops (BMW_FACELOOP), the boundary of a mesh (BMW_EDGEBOUNDARY) and the Select Loops operators (Edge
// Loops, Edge Rings, Select Loop Inner-Region, Select Boundary Loop). No UI; the selection lives on the vertices.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

// The walks. out: per edge (or per face for the face loop) 1 when in the walk; returns how many. 0 without memory or
// with an edge out of range.
uint32_t mesh_walk_edge_loop(const Mesh* m, uint32_t e, uint8_t* out_edges);
uint32_t mesh_walk_edge_ring(const Mesh* m, uint32_t e, uint8_t* out_edges);
uint32_t mesh_walk_face_loop(const Mesh* m, uint32_t e, uint8_t* out_faces);
uint32_t mesh_walk_boundary(const Mesh* m, uint32_t e, uint8_t* out_edges);

// Alt+click (Blender's mesh.loop_select / mesh.edgering_select) on edge e: in face mode the face loop, otherwise the
// edge loop (ring: the edge ring). SET replaces the selection; TOGGLE (Shift) adds the loop, or removes it when e is
// already selected; EXTEND adds, DESELECT removes (the double clicks of Emulate 3 Button Mouse). Clicking again on a
// boundary edge whose loop is all selected selects the whole boundary (and back). False when e is out of range.
typedef enum LoopSelectOp { LOOPSEL_SET = 0, LOOPSEL_TOGGLE, LOOPSEL_EXTEND, LOOPSEL_DESELECT } LoopSelectOp;
bool mesh_select_loop_click(Mesh* m, uint32_t e, SelectMode mode, bool ring, LoopSelectOp op);

// Select > Select Loops. Edge Loops / Edge Rings: the loops (rings) of every selected edge are added. Inner-Region:
// the faces enclosed by the selected edges, the smaller side of each loop (bigger: the larger). Boundary Loop: the
// edges around the selected faces (Blender then switches face mode to edge mode). Each returns how many edges /
// faces it selected (0: nothing changed).
uint32_t mesh_select_loops(Mesh* m, bool ring);
uint32_t mesh_select_loop_inner_region(Mesh* m, bool bigger);
uint32_t mesh_select_boundary_loop(Mesh* m);

// Select Linked (Blender's L, Shift+L and Ctrl+L; delimit_seams: its default Delimit Seam). The parts connected
// through edges (with seams, when delimited: the faces joined across edges that are not seams, and their vertices)
// that touch the selection (Ctrl+L), or the one element under the mouse (a vertex, edge or face as the select mode
// says; deselect: Shift+L removes them). Over the thread pool. Return how many vertices changed.
uint32_t mesh_select_linked(Mesh* m, bool delimit_seams);
uint32_t mesh_select_linked_pick(Mesh* m, SelectMode mode, uint32_t element, bool deselect, bool delimit_seams);
// The cached topology of the last mesh (loop selection keeps it between clicks).
void mesh_select_cache_free(void);

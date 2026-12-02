// Tearing and cutting cloth, and internal springs (S20 of the plan). Mesh level, no scene.
//
// The cloth pipeline (cloth.c) works on a fixed number of vertices: the cache, the pins, the bakes. So a tear does not
// change the simulated topology: the input mesh is split once along the tear path (every vertex of the path becomes
// one copy per side) and each pair of copies is held together by a weld (a sewing spring of the solver). Tearing is
// turning welds off: by force, when a weld's two sides are pulled further apart than the gap; or all at once at a
// frame (the cut). The mesh shown has the intact welds merged back, so nothing shows along the path until it opens.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

typedef struct ClothTear {
    Mesh split;           // the input with the path's vertices duplicated (the same faces and loops' order)
    uint32_t* src;        // per vertex of split: the input vertex it is (a copy of)
    uint32_t (*weld)[2];  // pairs of split's vertices that are the same input vertex, one per side of the path
    int weld_count;
    int path_edges;       // edges of the input on the path
} ClothTear;

// The edges of m (pairs of its vertices) that follow a polyline: each point snaps to the nearest vertex (world: the
// vertices' positions the polyline is compared with) and consecutive ones are joined by a walk over the mesh's edges
// toward the next. malloc'd in *edges (NULL when none); returns how many.
int cloth_tear_path_polyline(const Mesh* m, const vec3* world, const vec3* pts, int npts, uint32_t (**edges)[2]);
// The edges whose two vertices have the group's weight at 0.5 or more (w: one weight per vertex).
int cloth_tear_path_group(const Mesh* m, const float* w, uint32_t (**edges)[2]);

// Splits `in` along the edges (pairs of its vertices; the ones that are not edges of faces are ignored): the corners
// around a path vertex that are joined by edges off the path stay one vertex, each other group gets a copy (with the
// vertex's weights). A path that ends inside the mesh splits nothing at its end; a path across the whole mesh leaves
// two pieces held only by the welds. False without memory or when nothing was split (t is then empty).
bool cloth_tear_split(const Mesh* in, const uint32_t (*edges)[2], int edge_count, ClothTear* t);
void cloth_tear_free(ClothTear* t);

// Which welds are open in a shape (pos: one position per vertex of split): the two sides further apart than gap.
// broken (weld_count bytes) only gains: a weld already broken stays. Returns how many broke now.
int cloth_tear_update(const ClothTear* t, const vec3* pos, float gap, uint8_t* broken);

// The mesh shown: split at `pos` (object space, one per vertex of split) with the welds that are not broken merged
// back at the middle of their two sides. out is rebuilt; map (may be NULL; split.vert_count entries) gets each split
// vertex's index in out. False without memory.
bool cloth_tear_output(const ClothTear* t, const vec3* pos, const uint8_t* broken, Mesh* out, uint32_t* map);

// Internal springs (Blender's cloth Internal Springs): for a mesh that encloses a volume, each vertex is tied to the
// vertex across it (the closest one inside a cone of max_angle radians around the inward normal whose own normal
// faces back), no further than max_length (0: no limit). world: the vertices' positions; step > 1 ties every step-th
// vertex only. malloc'd pairs in *pairs; returns how many.
int cloth_internal_springs(const Mesh* m, const vec3* world, float max_length, float max_angle, int step, uint32_t (**pairs)[2]);

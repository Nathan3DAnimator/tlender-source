// Pointiness (the Geometry node's output), per vertex of the mesh rendered, as Cycles computes it
// (blender/mesh.cpp attr_create_pointiness): vertices at the same position welded, the angle between the vertex normal
// (faces weighted by corner angle) and the mean direction of its edges over pi, then one blur over the neighbors.
// Flat 0.5, convex above (a cube's corners 0.69591), concave below (0.30409). A vertex with no edge reads 0.
#pragma once
#include <stdbool.h>

struct Mesh;

// out: the caller's, m->vert_count floats. Only temporaries are allocated inside. False without memory (out is all 0.5).
// Reads co, the faces and the loose edges (no derived data).
bool mesh_pointiness(const struct Mesh* m, float* out);

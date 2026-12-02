// Voxelized emitters and colliders of a step (smoke_emit.c): SmokeFrameEmitter weights over the domain's virtual grid.
#pragma once
#include "smoke.h"

// A unit shape (SmokeShape: sphere of radius 1, box [-1, 1]^3, cylinder / cone / torus / capsule as Blender's
// primitives) through obj_to_domain; thickness: a band outside the surface (m). normals: the outward normals too.
bool smoke_emit_shape(SmokeFrameEmitter* e, const SmokeGrid* g, int shape, mat4 obj_to_domain, float thickness, bool normals);
// Triangles in the domain frame (3 points each). closed: inside by ray parity + the band; open: the band (at least one
// cell) only.
bool smoke_emit_mesh(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* tri, int ntri, bool closed, float thickness);
bool smoke_emit_spheres(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* centers, int count, float radius);
bool smoke_emit_polyline(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* pts, int count, float radius);
void smoke_emit_free(SmokeFrameEmitter* e);

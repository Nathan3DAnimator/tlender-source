// A set of spheres that fills the shape of a mesh (for collisions between particles, kernel/particle_contact.h): the
// interior of the mesh on a voxel grid (inside by the parity of rays along the three axes, the majority wins), each
// inside voxel's distance to the surface, then spheres picked greedily at the deepest voxel not covered yet (the medial
// axis, as sphere-tree builders do: Hubbard 1996, Bradshaw & O'Sullivan 2004), each as large as fits plus half a voxel,
// until the count is reached or every inside voxel is covered. A mesh without an inside (open, flat) gets spheres of one
// voxel spread over its surface by farthest-point sampling. The quality numbers compare the union of the spheres with
// the mesh: how far the mesh's surface points are from the union's surface (mean and worst, relative to the bounding
// radius) and how much of the inside it covers.
#pragma once
#include <stdbool.h>

#include "math3d.h"

#define SHAPE_MAX_SPHERES 64

typedef struct ShapeSpheres {
    float s[SHAPE_MAX_SPHERES][4]; // center xyz, radius
    int count;
    float bound;       // radius of the sphere around the origin holding every sphere
    float vol_radius;  // radius of the sphere with the mesh's volume (its inside voxels): against the meshes
    float err_mean, err_max; // surface distance to the union, relative to the bounding radius
    float coverage;    // share of the inside voxels in the union (1 with no inside)
} ShapeSpheres;

// tris: 3 points per triangle (in the space the spheres are wanted in). max_spheres 1..SHAPE_MAX_SPHERES; res: voxels
// along the longest side (24). False when there is nothing (the set is then one sphere of the bounds).
bool shape_spheres_build(const vec3* tris, int ntris, int max_spheres, int res, ShapeSpheres* out);

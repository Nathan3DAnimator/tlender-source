// Spatial queries for snapping and the edit tools' hover previews, fast on meshes of millions of triangles: a
// triangle BVH per mesh (ray hits: the face under the mouse) and a screen grid of projected vertices and edges (the
// elements within a few pixels of the mouse), plus Blender's snapping settings (Shift+Tab) and the snap target
// search. No UI.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"
#include "view3d.h"

// --- Triangle BVH ------------------------------------------------------------------------------------------------

typedef struct MeshBvh {
    float (*bmin)[3], (*bmax)[3]; // per node
    uint32_t* child;              // per node: first child (inner) or first triangle (leaf)
    uint16_t* count;              // per node: triangles in a leaf, 0 for inner nodes (children child, child + 1)
    uint32_t* tris;               // triangle order
    uint32_t node_count;
    uint32_t revision;            // the mesh revision it was built for
    const Mesh* mesh;
} MeshBvh;

bool mesh_bvh_build(MeshBvh* b, const Mesh* m); // over m's render triangles (rindices / tri_face)
void mesh_bvh_free(MeshBvh* b);
// The nearest hit along the ray (mesh space): distance (-1 none), the face and the point.
float mesh_bvh_ray(const MeshBvh* b, vec3 ro, vec3 rd, uint32_t* face, vec3* hit);

// --- Snapping (settings in snap_settings.h) -------------------------------------------------------------------

#include "snap_settings.h"

// One mesh the snap search looks at: its object matrix and, in Edit Mode, which vertices move (they are skipped).
typedef struct SnapSource {
    const Mesh* mesh;
    mat4 obj;
    const bool* skip_verts; // NULL: none
    const MeshBvh* bvh;     // NULL: no face snapping on it
} SnapSource;

// The candidates projected on screen, bucketed in cells: built once per transform (the view and the targets don't
// move meanwhile), then each query looks at the cells around the mouse only.
typedef struct SnapGrid {
    float cell;
    int cols, rows;
    float x0, y0;
    uint32_t* start;      // per cell: into items
    uint32_t* items;      // (source << 28 | element): vertices and edges, see snap.c
    uint32_t item_count;
    float (*vpix)[2];     // per source vertex: screen position (NAN: behind the eye)
    uint32_t* vbase;      // first vpix of each source
    int source_count;
    SnapSource src[16];
} SnapGrid;

bool snap_grid_build(SnapGrid* g, const View3D* v, const SnapSource* src, int n, uint8_t elements);
void snap_grid_free(SnapGrid* g);

typedef struct SnapHit {
    bool found;
    int kind;     // SnapElement
    vec3 co;      // world
    vec3 normal;  // world (faces; edges: zero)
    int source;
    uint32_t index; // vertex, edge or face
} SnapHit;
// The snap target under the mouse within radius_px, the closest kind first as Blender (vertex, edge midpoint, edge,
// face); from_point (world) gives the Perpendicular target on edges when not NULL.
SnapHit snap_find(const SnapGrid* g, const View3D* v, float mx, float my, float radius_px, uint8_t elements,
                  const vec3* from_point);

// Retopology core (no UI): the target surface (the high poly) with a BVH answering rays and nearest points fast on
// meshes of millions of triangles, and the manual tools' geometry, as the best retopology tools do it (Blender's Poly
// Build and snapping, RetopoFlow's PolyStrips / Contours / Strokes / Patches / Tweak / Relax, Maya's Quad Draw, 3D-Coat,
// TopoGun): every new or moved vertex lands on the target's surface. The retopo mesh is edited in its object's space;
// the surface is in world space (the target object's matrix applied), so the two objects may be anywhere.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

// --- Target surface ---------------------------------------------------------------------------------------------

typedef struct RetopoSurface {
    vec3* p;                  // world positions
    uint32_t (*tri)[3];
    vec3* tn;                 // unit triangle normals
    uint32_t* tri_face;       // the source mesh's face of each triangle
    uint32_t vert_count, tri_count;
    // BVH: node k covers order[child[k] .. child[k] + count[k]) when count[k] > 0, else children child[k], child[k] + 1
    float (*bmin)[3], (*bmax)[3];
    uint32_t* child;
    uint32_t* count;
    uint32_t* order;
    uint32_t node_count;
    float diag;               // the bounding box's diagonal
    uint64_t key;             // what it was built from (retopo_surface_key)
} RetopoSurface;

// Built from the mesh's faces (n-gons triangulated by their own triangles) with its object's world matrix; the BVH in
// parallel. False without memory.
bool retopo_surface_build(RetopoSurface* s, const Mesh* m, mat4 world);
// Several meshes with their world matrices in one surface (the manual tools draw on every visible object).
bool retopo_surface_build_many(RetopoSurface* s, const Mesh* const* m, const mat4* world, int n);
// From raw world triangles (tests, the automatic retopology's output).
bool retopo_surface_build_raw(RetopoSurface* s, const vec3* p, uint32_t nv, const uint32_t (*tri)[3], uint32_t nt);
void retopo_surface_free(RetopoSurface* s);
uint64_t retopo_surface_key(const Mesh* m, mat4 world); // rebuild when it changes
// Nearest hit along the ray (world): distance, -1 none; hit point, its triangle's normal and the triangle.
float retopo_surface_ray(const RetopoSurface* s, vec3 ro, vec3 rd, vec3* hit, vec3* normal, uint32_t* tri);
// Nearest surface point to p within max_dist (FLT_MAX: anywhere). False when none.
bool retopo_surface_nearest(const RetopoSurface* s, vec3 p, float max_dist, vec3* out, vec3* normal, uint32_t* tri);
// The interpolated (smooth) normal at a point of triangle t: the vertex normals of the triangle's corners.
vec3 retopo_surface_normal_at(const RetopoSurface* s, uint32_t tri, vec3 p);

// --- Projection ---------------------------------------------------------------------------------------------------

typedef struct RetopoCtx {
    Mesh* m;                  // the retopo mesh (its object's space)
    mat4 obj, inv;            // its object's world matrix and inverse
    const RetopoSurface* surf;
    bool mirror_x;            // symmetry: vertices near local X = 0 stay on it (the Mirror modifier with clipping)
    float mirror_dist;        // how near (local units)
} RetopoCtx;

void retopo_ctx_init(RetopoCtx* c, Mesh* m, mat4 obj, const RetopoSurface* surf);
// A world point onto the surface (the nearest point), then back to the mesh's space; the symmetry plane kept.
vec3 retopo_snap_local(const RetopoCtx* c, vec3 world);
// Moves the vertices (all when verts is NULL) onto the surface. Returns how many moved. Updates the mesh positions.
uint32_t retopo_project_verts(RetopoCtx* c, const uint32_t* verts, uint32_t n);
// Tangential relaxation (RetopoFlow's Relax, Quad Draw's Shift brush): each vertex moves toward its neighbors'
// average (weights[v] 0..1, NULL = 1 for the selected... see mask), then back onto the surface. Boundary vertices
// stay when lock_boundary. mask: per vertex 0 = untouched (NULL: all). In parallel; returns the moved count.
uint32_t retopo_relax(RetopoCtx* c, const float* weights, int iterations, float strength, bool lock_boundary);

// --- Tools ------------------------------------------------------------------------------------------------------

// Vertices of the mesh within dist (local) of p, the nearest; UINT32_MAX none. skip: ignored vertex (UINT32_MAX none)
uint32_t retopo_nearest_vert(const Mesh* m, vec3 p, float dist, uint32_t skip);
// A vertex at the local point unless one is within weld (then that one): Quad Draw's Auto-weld.
uint32_t retopo_vert_weld(Mesh* m, vec3 local, float weld);
// Adds a face, its winding chosen so that its normal follows the surface's (normal_world) and its neighbors'. Skips
// a face whose vertices repeat or that exists already. Returns the face index or UINT32_MAX. mesh_rebuild after.
uint32_t retopo_add_face(RetopoCtx* c, const uint32_t* verts, int n);

// PolyStrips: a strip of quads along a stroke on the surface (world points), width wide (world), with `segments`
// quads (0: by the length / width). The ends weld to vertices within weld (local). Returns the faces made.
uint32_t retopo_strip(RetopoCtx* c, const vec3* stroke, int n, float width, int segments, float weld);
// Strokes: with a selected edge chain (open or closed), a grid of quads from it to the stroke (its points resampled
// to the chain's count, rows by the distance / spacing); without one, a chain of vertices and loose edges spaced by
// `spacing` (world). The far side ends selected (the next stroke goes on from it). Returns the new vertices.
uint32_t retopo_strokes(RetopoCtx* c, const vec3* stroke, int n, float spacing, float weld);
// Contours: the loop where the plane through the stroke (and the view direction) cuts the target around the
// stroke, resampled to `count` vertices (world, out[count]); false when the plane cuts nothing closed there.
bool retopo_contour_loop(const RetopoSurface* s, vec3 a, vec3 b, vec3 view_dir, int count, vec3* out, bool* closed);
// Adds the ring (world points), bridged with quads to the selected boundary loop of the same count when there is
// one (rotated and turned to match it); the ring ends selected. Returns the new faces (0 for a lone ring).
uint32_t retopo_contour_add(RetopoCtx* c, const vec3* ring, int count, bool closed);
// Patches: fills the selected boundary loop with quads (a Coons grid when it has 4 sides with equal opposites,
// otherwise rings inset toward the middle and a ladder; one triangle when the count is odd), the inside relaxed on
// the surface. Returns the faces made (0: no loop selected).
uint32_t retopo_patch(RetopoCtx* c);
// Extend a boundary edge (Quad Draw / Poly Build): a quad from edge e to the two points (world), each welded to a
// vertex within weld (local). Returns the face.
uint32_t retopo_extend_edge(RetopoCtx* c, uint32_t e, vec3 pa_world, vec3 pb_world, float weld);
// Quad Draw's Shift+click: the face of the free/boundary vertices around the mouse; verts in any order (sorted around
// their center on the surface).
uint32_t retopo_fill_verts(RetopoCtx* c, const uint32_t* verts, int n);
// Inserts an edge loop through the quad ring of edge e at factor t (0..1 along e from its first vertex); new vertices
// projected. Returns how many edges were cut.
uint32_t retopo_insert_loop(RetopoCtx* c, uint32_t e, float t);
// Boundary edges (one face) of the mesh: per edge 1.
uint8_t* retopo_boundary_edges(const Mesh* m);
// Deletes a vertex (and its faces) or a face, keeping the rest. True when something was removed.
bool retopo_delete_vert(Mesh* m, uint32_t v);
bool retopo_delete_face(Mesh* m, uint32_t f);
// Welds vertex `from` into `to` (faces and loose edges follow; faces that collapse go). Returns the index `to` has
// afterwards (the last vertex takes the freed slot). mesh_rebuild done.
uint32_t retopo_merge_verts(Mesh* m, uint32_t from, uint32_t to);

// --- Quality (the automatic retopology's report, the tests) ---------------------------------------------------------

typedef struct RetopoQuality {
    uint32_t verts, faces, quads, tris, ngons;
    float quad_pct;
    uint32_t irregular;       // interior vertices of valence != 4, boundary ones of valence != 3 (corners: 2)
    float irregular_pct;
    float dist_mean, dist_max; // from the result's vertices to the target (relative to the target's diagonal)
    float angle_dev;           // mean |corner angle - 90| of the quads (degrees)
    float angle_min;           // smallest corner angle (degrees)
    float edge_cv;             // edge length coefficient of variation
} RetopoQuality;
void retopo_quality(const Mesh* m, mat4 obj, const RetopoSurface* target, RetopoQuality* q);

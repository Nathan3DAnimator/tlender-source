// What the mesh editing operators (mesh_ops.h) share: the BMesh-like view of a mesh (the edge and face of each corner,
// the corners around each edge and vertex), a builder that makes new geometry out of a source mesh keeping its
// attributes (UVs, vertex groups, material slots, face and edge flags, creases and bevel weights), and the swap of a
// mesh's geometry that keeps its GPU and runtime state. No UI.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

#define MT_NONE UINT32_MAX

typedef struct MeshTopo {
    const Mesh* m;
    uint32_t* le;      // per loop: its edge (from its vertex to the next corner's)
    uint32_t* lf;      // per loop: its face
    uint32_t* estart;  // CSR edge -> loops, in loop order
    uint32_t* eloops;
    uint32_t* lpos;    // per loop: its place in its edge's list
    uint32_t* vstart;  // CSR vertex -> loops at the vertex
    uint32_t* vloops;
    uint32_t* vestart; // CSR vertex -> edges
    uint32_t* vedges;
} MeshTopo;

bool mesh_topo_build(MeshTopo* t, const Mesh* m); // m must be rebuilt (edges); false without memory
void mesh_topo_free(MeshTopo* t);

static inline uint32_t mt_ecount(const MeshTopo* t, uint32_t e) { return t->estart[e + 1] - t->estart[e]; }
static inline uint32_t mt_eloop(const MeshTopo* t, uint32_t e, uint32_t i) { return t->eloops[t->estart[e] + i]; }
static inline bool mt_eboundary(const MeshTopo* t, uint32_t e) { return mt_ecount(t, e) == 1; }
static inline bool mt_emanifold(const MeshTopo* t, uint32_t e) { return mt_ecount(t, e) == 2; }
static inline uint32_t mt_lv(const MeshTopo* t, uint32_t l) { return t->m->loops[l]; }
static inline uint32_t mt_lnext(const MeshTopo* t, uint32_t l) {
    uint32_t f = t->lf[l], s = t->m->face_start[f];
    return l + 1 < s + t->m->face_size[f] ? l + 1 : s;
}
static inline uint32_t mt_lprev(const MeshTopo* t, uint32_t l) {
    uint32_t f = t->lf[l], s = t->m->face_start[f];
    return l > s ? l - 1 : s + t->m->face_size[f] - 1;
}
static inline uint32_t mt_eother(const MeshTopo* t, uint32_t e, uint32_t v) {
    return t->m->edges[e][0] == v ? t->m->edges[e][1] : t->m->edges[e][0];
}
// The other corner on edge le[l] (the radial next): MT_NONE on a boundary.
static inline uint32_t mt_lradial(const MeshTopo* t, uint32_t l) {
    uint32_t e = t->le[l], n = mt_ecount(t, e);
    if (n < 2) return MT_NONE;
    return t->eloops[t->estart[e] + (t->lpos[l] + 1) % n];
}
static inline uint32_t mt_vdegree(const MeshTopo* t, uint32_t v) { return t->vestart[v + 1] - t->vestart[v]; }
uint32_t mesh_topo_find_edge(const MeshTopo* t, uint32_t a, uint32_t b); // MT_NONE when not an edge
// The corner of face f at vertex v, MT_NONE.
uint32_t mesh_topo_face_loop(const MeshTopo* t, uint32_t f, uint32_t v);
// The edges around vertex v in fan order (each next edge shares a face with the previous one, walking the faces'
// winding backwards: counter-clockwise seen from the normal side), with the face between edge i and edge i+1 in
// faces[i] (MT_NONE across a gap of a boundary vertex: then the walk starts at a boundary edge). Returns how many
// edges (at most cap); 0 when v has no edges. Non-manifold fans come out in a valid but arbitrary order.
uint32_t mesh_topo_vert_fan(const MeshTopo* t, uint32_t v, uint32_t* edges, uint32_t* faces, uint32_t cap);

// Selection read through the vertices: edges with both vertices selected, faces with all of them.
uint8_t* mesh_selected_edges_mask(const Mesh* m); // malloc'd, per edge 0/1
uint8_t* mesh_selected_faces_mask(const Mesh* m); // malloc'd, per face 0/1

// Mean value coordinates of point p over face f's corners (projected on its plane): w gets face_size[f] weights
// summing to 1 (Blender's interp_weights_poly_v3). p on a corner or an edge gets that corner / the two ends.
void mesh_face_interp_weights(const Mesh* m, uint32_t f, vec3 p, float* w);
// The UV at p inside face f (by those weights).
void mesh_face_uv_at(const Mesh* m, uint32_t f, vec3 p, float uv[2]);

// Builder: new geometry out of src. Vertices are copied (pos, weights) or made new (weights interpolated); faces copy
// a source face's slot, flags and pick assignment; edge data (flags, crease, bevel weight) of an edge whose two
// vertices are copies of the ends of a source edge is kept, other edges get it from tb_edge_data / tb_edge_from.
// The new vertices start unselected.
typedef struct TopoBuild {
    const Mesh* src;
    Mesh out;
    uint32_t* src_of;    // per new vertex: the source vertex it copies, MT_NONE
    uint32_t src_cap;
    uint32_t* copy_of;   // per source vertex: its first copy (tb_vert_copy), MT_NONE
    uint32_t (*epairs)[2];
    uint8_t* eflag;
    float* ecrease;
    float* ebw;
    uint32_t ecount, ecap;
    bool any_crease, any_bw;
} TopoBuild;

bool tb_begin(TopoBuild* b, const Mesh* src);
uint32_t tb_vert_copy(TopoBuild* b, uint32_t sv);       // a copy of source vertex sv (each call a new one)
uint32_t tb_vert_copy_once(TopoBuild* b, uint32_t sv);  // the first copy of sv (made when missing)
// A new vertex at p, weights mixed from source vertices sv[0..n) by w (NULL: equal).
uint32_t tb_vert_new(TopoBuild* b, vec3 p, const uint32_t* sv, const float* w, uint32_t n);
// A face over new vertices v[0..n) taking source face sf's attributes (MT_NONE: slot 0, flat), uv may be NULL.
void tb_face(TopoBuild* b, uint32_t sf, const uint32_t* v, const float (*uv)[2], uint32_t n);
// Source face sf copied as it is (its vertices through copy_of, made when missing).
void tb_face_copy(TopoBuild* b, uint32_t sf);
void tb_edge_data(TopoBuild* b, uint32_t a, uint32_t c, uint8_t flag, float crease, float bw);
void tb_edge_from(TopoBuild* b, uint32_t a, uint32_t c, uint32_t src_edge); // the source edge's data
// Loose edges of the source between copied vertices are kept. Rebuilds out and swaps it into dst (which may be src).
void tb_finish(TopoBuild* b, Mesh* dst);
void tb_abort(TopoBuild* b);

// dst takes src's geometry (editable and derived arrays; src is left empty and reset) keeping dst's GPU buffers and
// runtime state (everything from Mesh.infl_start on, which must stay the first runtime field). Revisions go up.
void mesh_replace_geometry(Mesh* dst, Mesh* src);

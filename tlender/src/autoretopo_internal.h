// Shared state of the automatic retopology's two files: autoretopo.c (input, hierarchy, fields) and
// autoretopo_mesh.c (extraction, cleanup, subdivision, relaxation, mirror).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "autoretopo.h"
#include "retopo.h"

enum { AR_FREE = 0, AR_LINE = 1, AR_CORNER = 2 };

// One level of the hierarchy: a graph of vertices with positions, normals, areas and the two fields.
typedef struct ArLevel {
    uint32_t n;
    vec3* p;
    vec3* nrm;
    float* area;
    uint32_t* adj_start; // CSR: neighbors of i are adj[adj_start[i] .. adj_start[i + 1])
    uint32_t* adj;
    float* adj_w;
    vec3* q;             // orientation field (unit tangent, a 4-RoSy representative)
    vec3* o;             // position field (the lattice node nearest the vertex)
    float* scale;        // the lattice spacing at the vertex
    uint8_t* ctype;      // AR_FREE / AR_LINE / AR_CORNER
    vec3* cdir;          // feature direction (lines) or one of the corner's edges
    vec3* cpt;           // a point on the feature line / the corner
    float* gw;           // guide weight 0..1
    vec3* gdir;          // guide direction
    float (*curv)[7];    // curvature tensor (6 entries of the symmetric 3x3) and its weight
    uint32_t* up;        // the vertex of the next coarser level it went into
    uint32_t (*down)[2]; // the vertices of the next finer level it came from (second UINT32_MAX)
    uint32_t* col_start; // graph coloring: the vertices of color c are col_verts[col_start[c] .. col_start[c + 1])
    uint32_t* col_verts;
    int colors;
    float mean_edge;
} ArLevel;

// A feature segment of the refined input (for the final snapping) and the grid that finds them.
typedef struct ArFeatures {
    vec3 (*seg)[2];
    uint32_t seg_count;
    vec3* corner;
    uint32_t corner_count;
    float cell;
    uint32_t grid_size;  // hash buckets
    uint32_t* bstart;    // per bucket: into items
    uint32_t* items;     // segment index, or corner | 0x80000000
} ArFeatures;

typedef struct ArContext {
    const AutoRetopoParams* prm;
    int task;
    // the refined input (level 0's geometry): triangles over its vertices
    vec3* p;
    uint32_t nv, nv_cap;
    uint32_t (*tri)[3];
    uint32_t nt, nt_cap;
    int32_t* tri_region;     // region of each triangle (features between different values)
    uint8_t* vplane;         // per vertex: bits of the symmetry planes it lies on
    ArLevel* lv;
    int nlevels;
    int extract_level;
    float h;                 // the target quad size (output)
    float h_extract;         // the lattice spacing the extraction runs at (2h for pure quads)
    ArFeatures feat;
    RetopoSurface surf;      // the refined input, for the projection
    // edges of the refined input: sorted unique (a < b) keys, flags (1 feature, 2 boundary)
    uint64_t* ekeys;
    uint8_t* eflag;
    uint32_t ne;
    AutoRetopoStats* stats;
    bool cancelled;
    float prog_lo, prog_hi; // the current stage's share of the progress bar
} ArContext;

// Output of the extraction / the cleaned mesh: positions, per vertex feature kind, faces in CSR.
typedef struct ArMesh {
    vec3* p;
    uint8_t* kind;   // AR_FREE / AR_LINE / AR_CORNER (feature snapping), | 0x10 on a symmetry plane (bits <<4)
    uint32_t nv, nv_cap;
    uint32_t* fstart; // nf + 1
    uint32_t* fv;
    uint32_t nf, nf_cap, nfv_cap;
} ArMesh;

// autoretopo.c
bool ar_progress(ArContext* c, float f); // false: cancelled
void ar_sort_u64(uint64_t* keys, uint32_t n); // radix sort
void ar_sort_kv_public(uint64_t* keys, uint32_t* vals, uint32_t n); // keys with a payload
float ar_lattice_spacing(const ArContext* c, int level, uint32_t i);

// fields helpers (autoretopo.c)
void ar_compat_orient_index(vec3 q0, vec3 n0, vec3 q1, vec3 n1, int* r0, int* r1);
vec3 ar_rotate90(vec3 q, vec3 n, int k);
bool ar_compat_position_index(vec3 p0, vec3 n0, vec3 q0, vec3 o0, vec3 p1, vec3 n1, vec3 q1, vec3 o1, float scale,
                              int s0[2], int s1[2], float* error);

// autoretopo_mesh.c
void ar_mesh_free(ArMesh* m);
bool ar_extract(ArContext* c, ArMesh* out);           // the quad graph and its faces from the extraction level
bool ar_cleanup(ArContext* c, ArMesh* m);             // n-gons split, holes filled, triangles paired, doublets out
bool ar_subdivide(ArContext* c, ArMesh* m);           // Catmull-Clark topology split (pure quads)
void ar_relax(ArContext* c, ArMesh* m, int iterations);
bool ar_mirror(ArContext* c, ArMesh* m);
bool ar_to_mesh(const ArMesh* a, Mesh* out);
void ar_features_free(ArFeatures* f);
void ar_debug_mesh(const char* what, const ArMesh* m);
bool ar_features_build(ArContext* c);
bool ar_feature_snap(const ArContext* c, vec3 p, float radius, bool corners_only, vec3* out);

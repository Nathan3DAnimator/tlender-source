// Building the meshes the modifiers make (mod_*.c): vertices with their group weights, faces with UVs, material and
// flags, and the edge attributes (seams, sharp, creases, bevel weights) set by vertex pair after the rebuild. Also the
// helpers several modifiers share (vertex normals, edge / face adjacency).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

typedef struct MeshBuild {
    const Mesh* like;            // settings (auto smooth, Weighted Normal, UV map, group names) come from it
    vec3* co;
    uint32_t nv, cv;
    float** w;                   // per group (like's groups when keep_groups), cv entries each
    int ngroups;
    uint32_t* loops;
    float (*uv)[2];
    uint32_t nl, cl;
    uint32_t *fstart, *fsize;
    uint16_t* fmat;
    uint8_t* fflag;
    uint32_t nf, cf;
    uint32_t (*ep)[2];           // edge attributes by vertex pair
    uint8_t* eflag;
    float *ecrease, *ebw;
    uint32_t ne, ce;
    uint32_t (*loose)[2];
    uint32_t nloose, cloose;
    bool any_crease, any_bw;
    bool failed;                 // out of memory somewhere (mb_finish then fails)
} MeshBuild;

// keep_groups: the vertex groups of like are carried (each new vertex starts with no weights).
void mb_init(MeshBuild* b, const Mesh* like, bool keep_groups, uint32_t vhint, uint32_t fhint, uint32_t lhint);
uint32_t mb_vert(MeshBuild* b, vec3 co);
// Weights of src's vertex sv (groups matched by index: src must have like's groups) onto dst / a blend of n of them.
void mb_weights_copy(MeshBuild* b, uint32_t dst, const Mesh* src, uint32_t sv);
void mb_weights_mix(MeshBuild* b, uint32_t dst, const Mesh* src, const uint32_t* sv, const float* f, int n);
void mb_weight_set(MeshBuild* b, int group, uint32_t v, float w);
// A face; uv may be NULL (zeros).
void mb_face(MeshBuild* b, const uint32_t* v, const float (*uv)[2], uint32_t n, uint16_t mat, uint8_t flag);
void mb_edge_attr(MeshBuild* b, uint32_t a, uint32_t c, uint8_t flag, float crease, float bw);
void mb_loose(MeshBuild* b, uint32_t a, uint32_t c);
// The edge attributes of src's edges onto the new vertex pairs map[a], map[b] (map: src vertex -> new, UINT32_MAX
// skips).
void mb_edge_attrs_from(MeshBuild* b, const Mesh* src, const uint32_t* map);
// out gets the mesh (rebuilt, the edge attributes set); the builder is freed. False without memory (out empty).
bool mb_finish(MeshBuild* b, Mesh* out);
// A mesh of the same topology to take the derived data from (the previous frame's output of the same stage, when
// only positions changed): mb_finish then copies it and updates the positions instead of rebuilding. NULL: none.
void mb_set_template(const Mesh* t);
const Mesh* mb_get_template(void);
uint32_t mb_template_hits(void); // how many builds used the template (tests)
void mb_free(MeshBuild* b);

// The input copied whole into out (topology, UVs, groups, attributes; no GPU or runtime state), rebuilt.
void mod_copy_mesh(Mesh* out, const Mesh* in);
// The stages that only move vertices (Displace, Delta Mush, Lattice, Shrinkwrap, Surface/Mesh Deform...):
// mod_deform_begin copies the input into out (mod_copy_mesh); mod_deform_end updates out's derived data and returns
// true, or frees it and returns false when nothing moved. With mod_deform_into set (per thread: the stack's positions
// path, modifier_eval.c), out is only a view of that array, the previous frame's output of the stage with the input's
// topology: begin copies the input's positions into it (false when the count differs) and end leaves the rest to the
// caller. out then has only co and vert_count; the deformer reads everything else from its input.
void mod_deform_into(vec3* co, uint32_t count); // NULL: off
bool mod_deform_into_on(void);
bool mod_deform_begin(Mesh* out, const Mesh* in);
bool mod_deform_end(Mesh* out, bool moved);
// Vertex normals (face normals weighted by corner angles, as Blender's), malloc'd vert_count entries; NULL no memory.
vec3* mod_vertex_normals(const Mesh* m);
// Per loop: its edge index (mesh_loop_edges) and per edge its two faces (UINT32_MAX when missing, a third and more
// faces are dropped) and use count; malloc'd, false without memory.
typedef struct EdgeFaces {
    uint32_t* loop_edge;  // [loop_count]
    uint32_t (*ef)[2];    // [edge_count]
    uint8_t* uses;        // [edge_count], capped at 255
    uint32_t* loop_face;  // [loop_count]
} EdgeFaces;
bool mod_edge_faces(const Mesh* m, EdgeFaces* t);
void mod_edge_faces_free(EdgeFaces* t);
// The face's UV at a point of its plane (mean value coordinates over the polygon; points off the plane are projected).
void mod_face_uv_at(const Mesh* m, uint32_t f, vec3 p, float out[2]);
// Polygon triangulation by ear clipping in the plane of the polygon (the indices into pts); returns the triangle count
// (n - 2), tris has 3 * (n - 2) entries.
uint32_t mod_polyfill(const vec3* pts, uint32_t n, uint32_t* tris);

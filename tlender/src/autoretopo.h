// Automatic retopology (no UI): a quad mesh that follows the shape of any input mesh, as Instant Meshes (Jakob et al.
// 2015) and QuadriFlow do it, with ZRemesher's / Quad Remesher's controls: a target face count, adaptive density by
// curvature, sharp edges / boundaries / region borders kept as edge loops, symmetry, and guide curves the user draws
// to steer the edge flow.
//
// The steps: the input welded and cut by the symmetry planes, refined until its edges are shorter than half the quad
// size; a hierarchy of coarser graphs (vertex pairs merged); a 4-RoSy orientation field smoothed extrinsically from
// the coarsest level down (features, guides and the principal curvature directions as constraints); a 4-PoSy position
// field (the lattice of the quads' corners) the same way; the quad graph extracted from the lattice (vertices on the
// same lattice node collapsed, neighbors along one lattice step joined), its faces traced, cleaned (diagonals and
// duplicates out, holes filled, triangles paired into quads) and, for pure quads, split once Catmull-Clark style (the
// extraction runs at twice the size); then relaxed on the input surface with the feature vertices kept on the
// features, and mirrored back across the symmetry planes. Every heavy pass runs on the thread pool.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

// A guide (ZRemesher's curves): a polyline on the surface, in the input mesh's space; the edge flow follows it.
typedef struct AutoRetopoGuide {
    const vec3* p;
    int n;
} AutoRetopoGuide;

typedef struct AutoRetopoParams {
    int target_faces;       // 5000
    float adaptive;         // 0..1: smaller quads where the surface curves (0: even quads), Quad Remesher's Adaptive Size
    bool pure_quads;        // all quads (true) or quad dominant (a few triangles and pentagons stay)
    float sharp_angle;      // radians: edges sharper than this become edge loops (Detect Hard Edges)
    bool detect_sharp;      // the angle test above
    bool keep_boundary;     // open edges stay as the border loops
    bool use_sharp_edges;   // marked sharp edges are features
    bool use_seams;         // UV seams are features
    bool use_materials;     // borders between material slots are features
    bool use_regions;       // borders between face_region values are features (face sets / polygroups)
    const int* face_region; // per input face, NULL: none
    uint8_t symmetry;       // bits 1 = X, 2 = Y, 4 = Z (the input's local axes, mirrored at 0)
    float curvature_align;  // 0..1: the edge flow follows the principal curvature directions
    const AutoRetopoGuide* guides;
    int guide_count;
    float guide_strength;   // 0..1
    int smooth_iterations;  // relaxation of the result on the surface (8)
    bool exact_count;       // a second pass when the face count misses the target by more than 10%
    uint32_t seed;          // the orientation field's random start
} AutoRetopoParams;

void autoretopo_params_default(AutoRetopoParams* p);

typedef struct AutoRetopoStats {
    uint32_t input_tris, work_verts; // the input's triangles; the refined working graph's vertices
    int levels, extract_level;
    float scale;                     // the quad size (input units)
    double t_prepare, t_hierarchy, t_orient, t_position, t_extract, t_smooth, t_total; // seconds
    int passes;                      // 2 when exact_count redid the positions
} AutoRetopoStats;

// Runs the remesher on `in` (its faces, in its own space) into `out` (reset; positions in the same space). task: a
// tasks.h id for the progress and the cancel button (0: none). Returns 1 on success, 0 on failure (no faces, out of
// memory), -1 when cancelled.
int autoretopo_run(const Mesh* in, const AutoRetopoParams* p, Mesh* out, AutoRetopoStats* stats, int task);

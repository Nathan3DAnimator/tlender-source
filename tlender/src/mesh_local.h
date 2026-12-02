// Running a mesh operator on the part of a large mesh it touches. mesh_local_begin cuts the region (the faces given,
// usually those touching the selection) out of the mesh into a small mesh of its own; mesh_local_apply runs the
// operator on a copy of that region and puts the result back, appended after the untouched faces. Applying again
// (Adjust Last Operation, a live preview) only replaces the appended part: the region kept in MeshLocal is the redo
// snapshot, so neither the operator nor the snapshot costs more than the region. The untouched part keeps its
// vertex order (minus the vertices only the region used), its faces' order and attributes. Only the final
// mesh_rebuild is over the whole mesh. No UI.
//
// Merge note: the splice copies every per-vertex (co, vsel, vertex group weights), per-face (face_start/size,
// face_mat, fflag, face_pick) and per-loop (loops, uv, lflag) array of Mesh by hand; a new array of that kind must be
// added to local_compact and local_append in mesh_local.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

typedef uint32_t (*MeshOpFn)(Mesh* m, const void* params);

typedef struct MeshLocal {
    bool active;
    Mesh sub;                // the region before the operator
    uint32_t* bound;         // per region vertex: its index in the kept mesh (UINT32_MAX: only the region used it)
    uint32_t keep_verts, keep_faces, keep_loops, keep_loose;
    // flagged edges of the kept part (vertex pairs in kept indices) with their data, for the rebuilds
    uint32_t (*kept_pairs)[2];
    uint8_t* kept_flag;
    float *kept_crease, *kept_bw;
    uint32_t kept_count;
    bool applied;            // the region's result is appended (apply replaces it)
    uint32_t result;         // what the last operator returned
} MeshLocal;

// The faces touching a selected vertex (face_mask per face 1), how many.
uint32_t mesh_local_selection_region(const Mesh* m, uint8_t* face_mask);
// Cuts the region out (m loses those faces until mesh_local_apply). False without memory or with an empty region.
bool mesh_local_begin(Mesh* m, const uint8_t* face_mask, MeshLocal* L);
// Runs op(copy of the region, params) and splices the result in; returns what op returned (0: the region is put back
// unchanged).
uint32_t mesh_local_apply(Mesh* m, MeshLocal* L, MeshOpFn op, const void* params);
void mesh_local_free(MeshLocal* L);
// The whole operator in one call: region from the selection (plus extra_faces when not NULL), begin, apply, free.
uint32_t mesh_op_local(Mesh* m, const uint8_t* extra_faces, MeshOpFn op, const void* params);

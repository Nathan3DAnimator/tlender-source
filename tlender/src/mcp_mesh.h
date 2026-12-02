// The mesh core of the MCP tools (MCP fase 1, F1/F2/F3/F5; notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"):
// limits, the validation of a mesh sent by an AI before anything enters the scene, building it with one rebuild, the
// integrity check after an operator, the measures of a mesh, topology stamps and the argument parsers of the mesh
// tools. mcp_mesh.c (pure part: no McpCall, tested directly) and mcp_mesh_measure.c (measures). Main thread; no GPU.
//
// Indices the AI sees: vertices, faces and loops (corners, in face order) as Mesh stores them; edges as Edit Mode
// numbers them (mesh_edge_verts: the face edges [0, edge_count), then the loose ones). They stay valid while the
// mesh's topology stamp (Mesh.topo_stamp, "topo" in the answers) stays: every answer that gives indices gives "topo",
// and every tool that takes indices takes an optional "topo" and refuses a different one (mcp_topo_check). Moving
// vertices, selecting, flags and UVs keep the stamp; adding or removing anything changes it (mesh_rebuild), and so
// does an undo that brought another topology back.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"
#include "mcp.h"

struct Scene;

// --- Limits (per call) ----------------------------------------------------------------------------------------------
// The HTTP body is at most 16 MB (MCP_BODY_MAX, mcp_net.c): ~500 thousand vertices as text. Larger meshes are built in
// several calls (create_mesh, then set_mesh_verts by ranges) or imported by the user.
#define MCP_MESH_MAX_VERTS 500000u     // create_mesh, set_mesh_verts, set_uv (corners: MCP_MESH_MAX_LOOPS)
#define MCP_MESH_MAX_FACES 1000000u
#define MCP_MESH_MAX_LOOPS 4000000u
#define MCP_MESH_MAX_FACE_SIZE 1024u   // corners of one n-gon (3 .. this)
#define MCP_MESH_MAX_EDGES_IN 2000000u // loose edges / edge lists / vertex pairs given in one call
#define MCP_MESH_MAX_COORD 1.0e6f      // |coordinate| in meters (and UV): larger, NaN or infinite is refused
#define MCP_PAGE_DEFAULT 1000u         // get_mesh: elements per page by default
#define MCP_PAGE_MAX 50000u            // ...at most (the answer stays under ~2 MB of text)
#define MCP_SELECTED_LIST_MAX 4096u    // mesh_op / mesh_select: selected indices listed in the answer (then "truncated")
#define MCP_WARN_LIST_MAX 16u          // examples listed per kind of warning (degenerate faces, open edges...)

_Static_assert(MCP_MESH_MAX_LOOPS <= UINT32_MAX / 4u, "loop indices and byte sizes fit in 32 bits");
_Static_assert(MCP_MESH_MAX_FACE_SIZE >= 3u, "a face has at least 3 corners");
_Static_assert(MCP_PAGE_DEFAULT <= MCP_PAGE_MAX, "default page within the maximum");

// --- A mesh sent by the AI ----------------------------------------------------------------------------------------------
// Views over arrays the tool parsed from the arguments (malloc'd by the mcp_arg_* parsers below, freed by the tool
// before it returns); nothing here owns memory. Optional arrays are NULL.
typedef struct McpMeshInput {
    const float* co;           // 3 per vertex, mesh space
    uint32_t vert_count;
    const uint32_t* face_size; // per face, 3..MCP_MESH_MAX_FACE_SIZE
    uint32_t face_count;
    const uint32_t* loops;     // the faces' vertices, face after face (sum of face_size)
    uint32_t loop_count;
    const float* uv;           // NULL or 2 per loop
    const uint32_t* edges;     // NULL or 2 per loose edge (pairs that are no face's edge)
    uint32_t edge_count;
    const uint8_t* smooth;     // NULL (all flat) or per face 0 / 1
    const uint16_t* face_mat;  // NULL (slot 0) or per face its material slot (< TL_MAX_SLOTS)
} McpMeshInput;

// What is wrong (the mesh is refused) and what is only odd (the mesh is made, the answer warns).
typedef enum McpMeshProblem {
    MCP_MESH_OK = 0,
    MCP_MESH_TOO_BIG,          // a count over the limits above
    MCP_MESH_NOT_FINITE,       // a coordinate or UV NaN, infinite or over MCP_MESH_MAX_COORD
    MCP_MESH_BAD_INDEX,        // a face corner or edge end >= vert_count
    MCP_MESH_FACE_TOO_SMALL,   // fewer than 3 corners
    MCP_MESH_FACE_TOO_BIG,     // more than MCP_MESH_MAX_FACE_SIZE
    MCP_MESH_REPEATED_VERTEX,  // a vertex twice in one face
    MCP_MESH_DUPLICATE_FACE,   // two faces on the same set of vertices
    MCP_MESH_LOOP_COUNT,       // sum of face_size != loop_count, or the UV count != 2 * loop_count
    MCP_MESH_BAD_EDGE,         // a loose edge with both ends on one vertex
    MCP_MESH_BAD_SLOT,         // a material slot >= TL_MAX_SLOTS
    MCP_MESH_NO_MEMORY
} McpMeshProblem;

typedef struct McpMeshReport {
    int problem;          // McpMeshProblem (MCP_MESH_OK: the mesh may be built)
    uint32_t where;       // the face, vertex or edge the problem is at
    uint32_t corner;      // ...and the corner in that face (MCP_MESH_BAD_INDEX, REPEATED_VERTEX)
    uint32_t other;       // the earlier face of MCP_MESH_DUPLICATE_FACE
    char message[320];    // one sentence for the AI: what, where, the valid range and the fix
    // Warnings (the mesh is made as given; the answer lists them with up to MCP_WARN_LIST_MAX examples)
    uint32_t degenerate_faces;   // area < 1e-12 m^2 (all corners on a line or a point)
    uint32_t nonmanifold_edges;  // edges of 3 or more faces
    uint32_t flipped_edges;      // edges two faces walk the same way (neighbors wound against each other)
    uint32_t loose_verts;        // vertices on no face and no edge
    uint32_t first_degenerate[MCP_WARN_LIST_MAX];
    uint32_t first_flipped_face[MCP_WARN_LIST_MAX]; // a face beside each flipped edge
} McpMeshReport;

// Checks in in O(loops log loops) (duplicate faces by their sorted vertex sets). True when in may be built; false with
// rep->problem and rep->message. Never touches a scene.
bool mcp_mesh_validate(const McpMeshInput* in, McpMeshReport* rep);
// Builds a validated in into m, which must be a reset, unused-by-anything slot (scene_alloc_mesh): vertices, faces
// (with UVs when given, mesh_add_face_uv), loose edges, smooth flags, material slots, then exactly one mesh_rebuild (and
// mesh_shading_changed / mesh_uv_changed when smooth / uv were given). no_uv is set when in->uv is NULL. False without
// memory: m is then freed back to a reset mesh (mesh_free + mesh_reset; it has no GPU buffers yet), so the caller only
// marks the slot unused. Ownership: m's arrays belong to the Scene (scene_clear / the delete operators free them).
bool mcp_mesh_build(Mesh* m, const McpMeshInput* in);

// The integrity of a mesh in the scene, O(loops): counts within capacities, face_start[f] + face_size[f] <=
// loop_count and contiguous, sizes >= 3, every loop < vert_count, edges within vert_count, per-face / per-loop /
// per-vertex arrays present for their counts, finite positions. mesh_op runs it after each operator: false (why set)
// means an operator bug; the tool then restores the snapshot and fails (the bad mesh never stays in the scene).
bool mcp_mesh_check(const Mesh* m, char* why, size_t cap);

// --- Measures (mcp_mesh_measure.c; F5 measure) --------------------------------------------------------------------------
typedef struct McpMeshMeasure {
    vec3 bmin, bmax;                // in the space of xf
    double area;                    // m^2 (triangulated faces as drawn, mesh_face_triangles)
    double volume;                  // m^3, signed sum over the triangles (divergence theorem); meaningful when closed
    bool closed;                    // no boundary and no non-manifold edge
    uint32_t boundary_edges;        // edges of one face (open borders)
    uint32_t nonmanifold_edges;     // edges of 3 or more faces
    uint32_t flipped_edges;         // edges two faces walk the same way
    uint32_t loose_verts, loose_edges;
    uint32_t degenerate_faces;
    uint32_t first_boundary[MCP_WARN_LIST_MAX]; // examples (edge indices), as many as the counts up to the cap
    uint32_t first_nonmanifold[MCP_WARN_LIST_MAX];
    uint32_t first_flipped[MCP_WARN_LIST_MAX];
} McpMeshMeasure;
// The base mesh (no modifiers, no deformation) with its vertices through xf (NULL: mesh space; the object's world
// matrix for "space":"world": areas and volume then include its scale). O(loops); no allocation beyond the edge-face
// counts (malloc'd and freed inside). False without memory.
bool mcp_mesh_measure(const Mesh* m, const mat4* xf, McpMeshMeasure* out);

// --- Topology and stability (mcp_mesh.c) ---------------------------------------------------------------------------
// The "topo" argument (optional): 0 and nothing written when absent or equal to m->topo_stamp; else mcp_fail with the
// two stamps and "call get_mesh again" and nonzero.
int mcp_topo_check(McpCall* c, const Mesh* m);
// What a topology operator kept, for the AI: before mesh_op the tool takes a McpMeshKeep (copies of the positions and
// faces, malloc'd), after it asks which old indices still name the same elements (verts: the first old vert_count
// positions unchanged; faces: the first old face_count faces with the same corners). mcp_mesh_keep_free frees it
// (always, on every path). The copies cost the mesh's co + loops + face arrays once per call.
typedef struct McpMeshKeep {
    vec3* co;
    uint32_t* loops;
    uint32_t* face_start;
    uint32_t* face_size;
    uint32_t vert_count, loop_count, face_count;
} McpMeshKeep;
bool mcp_mesh_keep_take(const Mesh* m, McpMeshKeep* k); // false without memory (k zeroed)
void mcp_mesh_keep_compare(const McpMeshKeep* k, const Mesh* m, bool* verts_kept, bool* faces_kept);
void mcp_mesh_keep_free(McpMeshKeep* k);

// --- Selection by indices (mcp_mesh.c; F2) ---------------------------------------------------------------------------
// The selection lives on the vertices (Mesh.vsel): a face or an edge is selected when all its vertices are. Selecting
// faces 0 and 1 of a cube may therefore select more faces than asked (all whose vertices end up selected). These set
// vsel from lists already validated (indices in range); mode: 0 set (only these), 1 add, 2 remove.
enum { MCP_SEL_SET = 0, MCP_SEL_ADD = 1, MCP_SEL_REMOVE = 2 };
void mcp_mesh_select_verts(Mesh* m, const uint32_t* v, uint32_t n, int mode);
void mcp_mesh_select_edges(Mesh* m, const uint32_t* e, uint32_t n, int mode);
void mcp_mesh_select_faces(Mesh* m, const uint32_t* f, uint32_t n, int mode);
// After mcp_mesh_select_faces with the faces asked: how many other faces are selected too (their vertices all are),
// the first up to cap written to extra. mesh_op refuses a face operator when > 0 unless "allow_implied": true, with
// the extra faces in the error and the fix ("run it on fewer faces per call, or allow_implied").
uint32_t mcp_mesh_implied_faces(const Mesh* m, const uint32_t* asked, uint32_t n, uint32_t* extra, uint32_t cap);
// The selected vertices / faces as an index list in the answer (up to MCP_SELECTED_LIST_MAX, then "truncated":true).
void mcp_jw_selected(JsonWriter* w, const Mesh* m);

// --- Arguments of the mesh tools (mcp_mesh.c) ---------------------------------------------------------------------
// Each writes a malloc'd array the caller frees (free(*out), also after a later failure; NULL on failure) and on a
// bad argument calls mcp_fail with the position and the fix ("co[31] is not a number", "co has 10 numbers: 3 per
// vertex", "faces[4] has 2 corners: at least 3") and returns false. A missing key: false without failing when
// optional (*out NULL, *n 0), so the tool decides.
// numbers: a flat array, count a multiple of `per` (3 for positions, 2 for UV), at most max_items * per; each finite
// and within MCP_MESH_MAX_COORD.
bool mcp_arg_floats(McpCall* c, const char* key, uint32_t per, uint32_t max_items, float** out, uint32_t* items);
// indices: whole numbers 0 .. limit - 1 (limit: the element count; the error gives the range), at most max_count;
// repeats refused when unique.
bool mcp_arg_indices(McpCall* c, const char* key, uint32_t limit, uint32_t max_count, bool unique, uint32_t** out,
                     uint32_t* count);
// faces: [[a,b,c,...], ...] or {"sizes":[...], "idx":[...]}; sizes and corners as McpMeshInput (indices are checked
// later by mcp_mesh_validate against the vertex count). Both arrays malloc'd.
bool mcp_arg_faces(McpCall* c, const char* key, uint32_t** sizes, uint32_t** loops, uint32_t* face_count,
                   uint32_t* loop_count);
// The mesh of the object named by argument `key` (a MESH object): its Scene.meshes index in *mesh and the object in
// *obj; NULL after mcp_fail ("\"Camera\" is a CAMERA: mesh tools take MESH objects (list_objects type=MESH)").
// edit_topology (the tools that add or remove elements, and set_mesh_verts): also refused when the mesh has Multires
// levels (multires_levels > 0: "apply or delete the Multires first").
Mesh* mcp_need_mesh(McpCall* c, const char* key, bool edit_topology, int* obj, int* mesh);
// --- The evaluated mesh (S4: get_mesh and measure with "evaluated":true) ---------------------------------------------
// What the viewport draws: the shape keys, the modifiers (viewport levels) and the armature's pose (object_eval_mesh).
// Its indices are not the base mesh's: answers give "evaluated":true and no "topo". The scene already holds this mesh;
// the limit bounds what reading it allocates (normals, the edges' faces) and walks.
#define MCP_EVAL_MAX_VERTS 1000000u
#define MCP_EVAL_MAX_LOOPS MCP_MESH_MAX_LOOPS
// The "evaluated" argument: 1 true, 0 false or absent, -1 after mcp_fail (not true / false).
int mcp_arg_evaluated(McpCall* c);
// The evaluated mesh of a mesh object, brought up to date (scene_evaluate; the animation is not evaluated: unkeyed
// poses stay). Valid until the scene changes: never kept across calls or frames, never written. NULL after mcp_fail
// (over the limit: how to lower it).
const Mesh* mcp_need_evaluated(McpCall* c, int obj);

// The other objects using that mesh (Mesh.refcount > 1): written as "shared_with":[names] into the answer of every tool
// that changes it (the edit changes them all, as Blender's linked data). Nothing when not shared.
void mcp_jw_shared_with(JsonWriter* w, const struct Scene* s, int mesh, int except_obj);
// "space": "local" (default) or "world": the object's world matrix (object_matrix after scene_update_world) and its
// inverse for writes. False after mcp_fail when the matrix can't be inverted (a zero scale: "scale X is 0").
bool mcp_arg_space(McpCall* c, const struct Scene* s, int obj, bool* world, mat4* to_world, mat4* to_local);

// Editable polygon mesh (shared vertices + n-gon faces) and its derived render data.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "vkctx.h"

#define TL_MAX_SLOTS 128 // material slots per object (the same definition as in material.h)

typedef struct MeshVertex {
    float pos[3];
    float nrm[3];
} MeshVertex;

typedef enum SelectMode { SELECT_VERTEX = 0, SELECT_EDGE = 1, SELECT_FACE = 2 } SelectMode;

#define TL_VGROUP_NAME_LEN 64

// Edge flags: UV seam, and sharp (Blender's "sharp_edge": the smooth shading of its faces does not cross it).
typedef enum MeshEdgeFlag { MESH_EDGE_SEAM = 1, MESH_EDGE_SHARP = 2 } MeshEdgeFlag;
// Face flags: smooth shading (Blender's "sharp_face" off): the face's corners take the normals of their fans of
// smooth faces around each vertex, interpolated over the face; flat faces show their own normal.
// Bits 1-2: the face strength of the Weighted Normal modifier's Face Influence (Blender's Set Face Strength, the
// "__mod_weightednormals_faceweight" attribute): 0 medium (the default), 1 weak, 2 strong (mesh_face_strength).
// MESH_FACE_BEVEL: made by the Bevel tool (mesh_bevel), so Unbevel tells a bevel's faces from the faces beside it
// whose vertices are all selected too (the selection lives on the vertices); MESH_FACE_BEVEL_CORNER: one of its vertex
// meshes (a corner patch, not a strip). Session only, not saved.
typedef enum MeshFaceFlag {
    MESH_FACE_SMOOTH = 1, MESH_FACE_STRENGTH_SHIFT = 1, MESH_FACE_STRENGTH_MASK = 6, MESH_FACE_BEVEL = 8,
    MESH_FACE_BEVEL_CORNER = 16
} MeshFaceFlag;
typedef enum MeshFaceStrength { MESH_STRENGTH_WEAK = 0, MESH_STRENGTH_MEDIUM, MESH_STRENGTH_STRONG } MeshFaceStrength;
// Weighted Normal (Blender's modifier, kept on the mesh like auto smooth and recomputed from the current positions,
// so it also follows the deformation): every corner gets the normal of its vertex (Keep Sharp: of its fan), made of
// the face normals weighted by face area, corner angle or both, the largest values first, each next value (more than
// thresh apart) divided once more by the weight (50 = plain weighting, 100 = only the largest).
typedef enum MeshWnMode { MESH_WN_FACE_AREA = 0, MESH_WN_CORNER_ANGLE, MESH_WN_FACE_AREA_ANGLE } MeshWnMode;
typedef struct MeshWeightedNormal {
    bool on;
    uint8_t mode;        // MeshWnMode
    bool keep_sharp;     // the sharp edges and flat faces keep their split (weights per fan)
    bool face_influence; // the face strengths win: only the strongest faces around a vertex count
    int weight;          // 1..100, 50
    float thresh;        // 0..10, 0.01
} MeshWeightedNormal;
// How the corner normals come out (mesh_normals_domain, Blender's bke::MeshNormalDomain): all faces flat (the face
// normals), all smooth without sharp edges (the vertex normals) or mixed (the fans of each vertex).
typedef enum MeshNormalsDomain { MESH_NORMALS_FACE = 0, MESH_NORMALS_POINT, MESH_NORMALS_CORNER } MeshNormalsDomain;
// UV Editor state of a face corner: selected (Blender's UV selection, separate from the mesh's) and pinned (kept by
// Unwrap, Blender's P).
typedef enum MeshLoopFlag { MESH_LOOP_UV_SELECT = 1, MESH_LOOP_UV_PIN = 2 } MeshLoopFlag;

// Vertex group (Blender keeps their names on the mesh since 3.0): one weight per vertex, 0 = not in the group.
typedef struct VertexGroup {
    char name[TL_VGROUP_NAME_LEN];
    float* w; // vert_cap entries
} VertexGroup;

// The matrix table of an Armature modifier on a mesh (armature_deform_layout): per vertex group its deform bone's
// matrix (gon 1) or a B-Bone's segments + 1 joint matrices (gon 2) from gbase[g]; gon 0: the group moves nothing.
// Shared by the CPU deformation and the GPU skinning (skin.h).
typedef struct DeformLayout {
    int group_count;
    int* gbone;          // deform bone of each group, -1
    uint32_t* gbase;
    uint8_t* gon;
    uint32_t mat_count;
    bool any_bbone;
    uint64_t key;        // the table's shape (groups' places and kinds): a change rebuilds what depends on it
    uint64_t names_key;  // what the groups were matched with (names, bones, deform flags, segments)
} DeformLayout;

typedef struct Mesh {
    bool used;
    int refcount;

    // Editable geometry. Face f uses loops[face_start[f] .. face_start[f] + face_size[f]).
    vec3* co;
    bool* vsel; // selection lives on vertices; edges/faces are selected when all their vertices are
    uint32_t vert_count, vert_cap;
    uint32_t* loops;
    uint32_t loop_count, loop_cap;
    uint32_t* face_start;
    uint32_t* face_size;
    uint32_t face_count, face_cap;
    float (*uv)[2];     // per loop: the UV map (Blender's "UVMap"); zeros where none was set
    uint8_t* lflag;     // per loop: MeshLoopFlag (UV selection and pins)
    uint32_t uv_revision; // bumped on every UV change (the textured viewport and the UV Editor follow it)
    uint16_t* face_mat; // per face: material slot index
    uint8_t* fflag;     // per face: MeshFaceFlag (smooth shading, face strength)
    // The UV map (Blender's UV Maps panel: one map here). no_uv: removed (uv stays allocated, all zeros: what the
    // render and the textured view read; exporters write no UVs); the UV operators add it back (mesh_uv_map_add).
    bool no_uv;
    char uv_name[TL_VGROUP_NAME_LEN]; // "UVMap"
    // Shade Auto Smooth (Blender's Smooth by Angle modifier, the Auto Smooth of 4.0 and before): edges between faces
    // more than auto_smooth_angle apart shade sharp without being marked, also while the vertices move.
    bool auto_smooth;
    float auto_smooth_angle; // radians (30 degrees, as Blender)
    MeshWeightedNormal wn;
    uint32_t shade_revision; // bumped on every change of the smooth faces, sharp edges or auto smooth
    // Loose edges: vertex pairs on no face (Blender's wire edges; the lines of most custom bone shapes). Kept by
    // mesh_rebuild; not in edges.
    uint32_t (*loose)[2];
    uint32_t loose_count, loose_cap;
    VertexGroup* vgroups;
    int vgroup_count, vgroup_cap, vgroup_active;
    uint32_t weight_revision; // bumped on every weight change (the deformation and the weight colors follow it)
    // Shape keys (shapekey.h: Blender's Key datablock of the mesh), NULL without any. The topology functions keep them.
    struct ShapeKeys* sk;
    // Sculpt Mode's data (sculpt.h: mask, face sets, hidden faces, remesh settings, multires levels), NULL without any.
    struct MeshSculptData* sd;
    // Named attributes (mesh_attr.h: what the simulations write, the Attribute node reads), NULL without any. The topology
    // functions here keep them.
    struct MeshAttrs* attrs;
    struct SkinLayers* skl;  // skin weights in layers and locked groups (skin_layers.h), NULL: none
    // Mesh picking (meshpick.h): faces assigned by hand to a bone, overriding the automatic region of each face.
    // face_pick: per face, 0 = automatic, k = the bone named pick_names[k - 1].
    uint16_t* face_pick;
    char (*pick_names)[TL_VGROUP_NAME_LEN];
    int pick_name_count;
    uint32_t pick_revision;   // bumped on every assignment change

    // Derived data, rebuilt by mesh_rebuild()
    uint32_t (*edges)[2];
    uint32_t edge_count, edge_cap;
    uint8_t* eflag;     // per edge: MeshEdgeFlag (seams); kept through mesh_rebuild by vertex pair
    // Per edge, 0..1, NULL = all 0: Blender's edge crease (Shift+E; Subdivision) and bevel weight (the Bevel modifier's
    // Weight limit), kept through mesh_rebuild by vertex pair like eflag.
    float* ecrease;
    float* ebweight;
    MeshVertex* rverts; // flat shaded: one copy of each vertex per face corner
    uint32_t rvert_count, rvert_cap;
    uint32_t* rindices;
    uint32_t rindex_count, rindex_cap;
    uint32_t* tri_face; // owning face of each triangle
    uint32_t tri_count, tri_cap;
    uint32_t revision; // bumped by mesh_rebuild (the Rendered viewport restarts on changes)
    uint32_t topo_stamp; // unique per topology (set by mesh_rebuild and mesh_copy): the caches of the faces' shape follow it
    vec3 bmin, bmax;
    // Corner fans of the smooth shading (mesh_rebuild, mesh_shading_changed): the smooth corners around a vertex that
    // share one normal (Blender's corner fans). corner_fan: per loop, its fan (UINT32_MAX: a flat face's corner); the
    // corners of fan k are fan_corners[fan_start[k] .. fan_start[k + 1]). corner_face: the face of each loop.
    // fan_pairs: the loop pairs (one per side) of the edges that may join fans (two smooth faces, not sharp, manifold,
    // same winding), kept for auto smooth's angle test when the vertices move. The render vertices' normals are the
    // corner normals.
    uint8_t normals_domain; // MeshNormalsDomain
    uint32_t* corner_fan;
    uint32_t* corner_face;
    uint32_t* fan_start;
    uint32_t* fan_corners;
    uint32_t fan_count;
    uint32_t (*fan_pairs)[2];
    uint32_t fan_pair_count;

    // Runtime, never copied or saved. Influences: the non-zero weights of each vertex, gathered from the groups
    // (infl_start has vert_count + 1 entries), rebuilt when the weights change. deformed: the mesh after the
    // Armature modifier (same topology, moved vertices), drawn and rendered instead of this one while deform_on.
    uint32_t* infl_start;
    uint16_t* infl_group;
    float* infl_w;
    uint32_t infl_weight_rev, infl_rev, infl_verts;
    bool infl_valid;
    // B-Bones (armature_deform): per influence, the first of the two segment joints it blends and the weight of the
    // second, kept while infl_bkey (weights, vertices, mesh to armature, the B-Bones' rest shapes) stays.
    uint8_t* infl_bseg;
    float* infl_bblend;
    uint64_t infl_bkey;
    DeformLayout* deform_layout;
    struct Mesh* deformed;
    bool deform_on;
    uint64_t deform_key;  // inputs of the current deformed copy (pose, transforms, revisions)
    uint32_t deform_rev;  // revision of this mesh the copy's topology comes from
    uint32_t deform_serial; // bumped on every new deformation (viewport render hash)
    // With GPU skinning (Scene.gpu_skinning) the deformed copy's vertices are computed only when something reads
    // them (object_eval_mesh): deform_pending says they are behind deform_key; deform_arm and deform_rel are the
    // Armature modifier's object and the armature in the mesh object's space at the last scene_evaluate.
    bool deform_pending;
    bool deform_sk;   // the shape keys apply first (shapekeys_evaluate), then the Armature modifier when deform_arm >= 0
    bool deform_dq;   // the Armature modifier preserves volume (dual quaternions)
    int deform_dq_group; // ...mixed per vertex by this vertex group's weights (Object.deform_dq_blend), -1: all dual quaternion
    int deform_arm;
    mat4 deform_rel;
    int deform_tissue; // the object (index + 1) whose Muscles & Fat modifier adds to the armature deformation (rigphys.h); 0: none
    // The faces around each vertex (mesh_adjacency), kept while topo_stamp and the counts stay.
    struct MeshAdjacency* adj;
    // GPU skinning state of the viewport (skin.h; the renderer owns it) and the deform_serial it shows.
    struct SkinGpu* skin;
    uint32_t skin_serial, skin_lines_serial; // the edge lines too (written only while shown)
    // The modifier stack's cache (modifier_eval.c): the result before the deforming stages, and the keys.
    struct ModCache* mod_cache;
    // On Cage (modifier_eval.c): in Edit Mode, where each vertex shows on the result of the last modifier with On Cage
    // (the edit overlay and the selection use these positions); cage_count 0: the mesh's own positions.
    vec3* cage_co;
    uint32_t cage_count, cage_cap;
    uint32_t cage_serial; // bumped whenever they change
    uint32_t ov_cage_serial; // the cage the edit overlay last uploaded (renderer)
    bool ov_tri_cage; // the selected triangles' list holds vertex indices into the cage positions (On Cage)
    // On Cage over a Subdivision (modifier_eval.c): the overlay follows the subdivided surface as in Blender. cage_wco:
    // the subdivided vertices (the first vert_count are cage_co); per edge, cage_eseg + 1 indices into it from
    // edges[e][0] to edges[e][1] (cage_epoly); per face, the quads [face_start * cage_fsub, (face_start + face_size) *
    // cage_fsub) of cage_quad. NULL: the cage's edges and faces are straight between its vertices.
    vec3* cage_wco;
    uint32_t cage_wco_count, cage_wco_cap;
    uint32_t* cage_epoly;
    uint32_t cage_eseg, cage_epoly_cap;
    uint32_t (*cage_quad)[4];
    uint32_t cage_fsub, cage_quad_cap;
    uint32_t cage_face_point; // the level-1 face points' first index in cage_wco (the face dots)
    // the renderer's lines and tint over it (non-indexed: position and selection per vertex)
    GpuBuffer ov_cw_pos, ov_cw_sel, ov_cw_tri;
    uint32_t ov_cw_count, ov_cw_tri_count, ov_cw_serial;
    // Edit Mode hiding (mesh_hide.h): the visible edges and the visible triangles as index buffers (renderer)
    GpuBuffer ov_vis_eidx, ov_vis_tri;
    uint32_t ov_vis_ecount, ov_vis_tri_count;
    bool ov_hidden; // something is hidden: draw the visible lists
    // Weight Paint colors: a vertex buffer of the drawn mesh (positions, normals, colors) for the active group.
    GpuBuffer wp_vbo;
    uint64_t wp_key;
    // Textured / UV Grid shading: positions, normals and UVs of the drawn mesh, and its triangles by material slot.
    GpuBuffer tex_vbo, tex_ibo;
    uint64_t tex_key;
    uint32_t tex_slot_first[TL_MAX_SLOTS], tex_slot_count[TL_MAX_SLOTS];
    // Mesh picking highlight: the drawn mesh's triangles grouped by control bone (meshpick_highlight_indices).
    GpuBuffer pick_ibo;
    uint64_t pick_ibo_key;
    // The reduced proxy drawn while animating (skin_proxy_triangles over this mesh's vertices), for revision proxy_rev
    GpuBuffer proxy_ibo;
    uint32_t proxy_count, proxy_rev;

    // GPU state, owned by the renderer
    bool gpu_dirty;
    bool gpu_moved_only; // only the vertices moved since the last upload (the index buffer stays)
    // Only what `dirty` marks changed since the last upload (mesh_update_positions_verts): the renderer copies those
    // ranges. gpu_dirty (the whole mesh) wins over it.
    bool gpu_partial_dirty;
    struct MeshDirty* dirty;
    bool ebo_stale;      // the edge lines are rebuilt when drawn (they show only for selected objects, X-ray)
    bool overlay_dirty; // the selection, the seams or the select mode may have changed (Edit Mode overlay)
    int overlay_mode;
    GpuBuffer vbo, ibo, ebo;
    // Edit Mode overlay in device memory (renderer_prepare): positions and selection flags of the vertices, the edges
    // and the seams as indices into them, the selected triangles as indices into vbo, and the face dots (centers and
    // their selection). Moving vertices uploads only their ranges (gpu_partial_dirty); a selection change only the
    // flags that changed (compared with the copies last uploaded).
    GpuBuffer ov_pos, ov_sel, ov_eidx, ov_tri, ov_seam, ov_dot_pos, ov_dot_sel;
    uint32_t ov_tri_count, ov_seam_count, ov_dot_count;
    // The sharp, creased and bevel-weighted edges as indices into ov_pos (the Edit Mode overlays of those edges).
    GpuBuffer ov_sharp, ov_crease, ov_bevel;
    uint32_t ov_sharp_count, ov_crease_count, ov_bevel_count;
    uint32_t ov_topo;     // topo_stamp the overlay was made for (0: none)
    uint32_t ov_loose;    // loose edges in ov_eidx, after the face edges (the Edit Mode overlay draws them too)
    uint32_t ov_tri_topo; // and the one of the selected triangles' list
    bool ov_pos_stale;    // positions and face centers to upload whole
    uint32_t ov_pos_serial; // bumped whenever the renderer uploads moved vertices (the Edit Mode normals follow it)
    uint8_t* ov_sel_last; // per vertex: the selection last uploaded
    uint8_t* ov_dot_last; // per face (face mode)
} Mesh;

// Where Edit Mode shows and picks the vertices: on the cage (On Cage modifiers) or the mesh's own positions.
static inline const vec3* mesh_edit_co(const Mesh* m) {
    return m->cage_co && m->cage_count == m->vert_count ? m->cage_co : m->co;
}

void mesh_reset(Mesh* m);           // empty, used mesh
void mesh_free(Mesh* m);            // frees CPU data (GPU buffers must be released first)
uint32_t mesh_add_vert(Mesh* m, vec3 p);
void mesh_add_face(Mesh* m, const uint32_t* verts, uint32_t n);
// A loose edge between vertices a and b (no face; ignored when a == b or out of range).
void mesh_add_loose_edge(Mesh* m, uint32_t a, uint32_t b);
// The pairs that are not edges of a face nor loose edges already become loose edges (a file's edge list).
void mesh_add_loose_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n);
// Same, with one UV per corner (uv may be NULL).
void mesh_add_face_uv(Mesh* m, const uint32_t* verts, const float (*uv)[2], uint32_t n);
void mesh_copy(Mesh* dst, const Mesh* src); // geometry, selection and vertex groups; no GPU or runtime state
// Adds src's vertices (moved by xf) and faces (UVs kept, material slot mat_slot) to m; they become its selection
// (Shift+A in Edit Mode, Ctrl+V); src's vertex groups and shape keys go along by name. Rebuilt. False without memory.
bool mesh_append(Mesh* m, const Mesh* src, mat4 xf, uint16_t mat_slot);
void mesh_rebuild(Mesh* m);         // after any geometry change
// Tests: false makes mesh_rebuild serial at any size (large meshes are rebuilt over the thread pool, same result).
extern bool g_mesh_rebuild_parallel;
// Tests: every mesh_rebuild adds one (main thread's count; the MCP tests check one rebuild per call). Defined in mesh.c
// by the MCP fase 1 work (F0.2); nothing reads it before.
extern uint32_t g_mesh_rebuild_count;
// After moving vertices without changing the topology: render vertices, face normals and bounds (edges stay).
void mesh_update_positions(Mesh* m);

// Partial updates of huge meshes (mesh_partial.c). After moving only some vertices (same topology): the render
// vertices and normals of the faces around them, the smooth fans they touch and the bounds, and marks in Mesh.dirty
// what changed, so the renderer uploads only those ranges (gpu_partial_dirty). verts: any order, repeats allowed.
// Falls back to mesh_update_positions when many vertices moved (more than half) or the shading needs the whole
// mesh (auto smooth with mixed fans, Weighted Normal). Tools that move part of a mesh (G/R/S, shape keys, sculpt-like
// edits) should call this instead of mesh_update_positions / mesh_rebuild.
void mesh_update_positions_verts(Mesh* m, const uint32_t* verts, uint32_t count);
// What changed since the renderer's last upload: a bit per render vertex (loop), per vertex (the Edit Mode overlay's
// positions) and per face (its face dot). Sized to the counts of the last partial update.
typedef struct MeshDirty {
    uint64_t* loops;
    uint64_t* verts;
    uint64_t* faces;
    uint32_t nloops, nverts, nfaces;
} MeshDirty;
// The set bits of a bitmap as ranges [first, last) (gaps up to `gap` bits joined); returns how many, or cap + 1 when
// they don't fit in out (then upload the whole thing).
uint32_t mesh_dirty_ranges(const uint64_t* bits, uint32_t nbits, uint32_t gap, uint32_t (*out)[2], uint32_t cap);
void mesh_dirty_clear(Mesh* m); // after the upload (also done by every full update)
// The faces around each vertex (CSR: faces of v in faces[start[v] .. start[v + 1]), a face once per corner, in face
// order), cached on the mesh until its topology changes (topo_stamp). NULL without memory.
typedef struct MeshAdjacency {
    uint32_t topo, verts, faces, loops; // what it was built for
    uint32_t* start;                    // verts + 1
    uint32_t* face;                     // loops
} MeshAdjacency;
const MeshAdjacency* mesh_adjacency(Mesh* m);
// The cached one only when it is still valid (nothing built nor freed: safe on a shell copy of a mesh), else NULL.
const MeshAdjacency* mesh_adjacency_peek(const Mesh* m);
// The lists built into out, not cached (mesh_adjacency_release frees them); false without memory.
bool mesh_adjacency_build(const Mesh* m, MeshAdjacency* out);
void mesh_adjacency_release(MeshAdjacency* a);
uint32_t mesh_new_topo_stamp(void); // a unique topo_stamp (mesh_rebuild, mesh_copy and code that swaps geometry)
void mesh_partial_free(Mesh* m); // the adjacency and the dirty bitmaps (mesh_free calls it)

// Vertex groups. Names are unique on the mesh ("Group", "Group.001"...).
int mesh_vgroup_add(Mesh* m, const char* name); // returns the new group (made active), -1 without memory
void mesh_vgroup_remove(Mesh* m, int group);
int mesh_vgroup_find(const Mesh* m, const char* name);
void mesh_vgroup_rename(Mesh* m, int group, const char* name);
float mesh_weight(const Mesh* m, int group, uint32_t vert);
void mesh_set_weight(Mesh* m, int group, uint32_t vert, float w); // clamped to [0, 1]
void mesh_weights_changed(Mesh* m);
// Blender's Limit Total (Weight Paint > Weights): each vertex keeps its `limit` largest weights, the others leave
// their groups. Normalize All: each vertex's weights scaled to sum to 1 (vertices without any stay). mask: per group,
// 0 = left alone and not counted (NULL: all); selected_only: the selected vertices only. Return how many changed.
uint32_t mesh_weights_limit_total(Mesh* m, int limit, const uint8_t* mask, bool selected_only);
uint32_t mesh_weights_normalize(Mesh* m, const uint8_t* mask, bool selected_only);
// Blender's Vertex Groups panel in Edit Mode. Assign: the selected vertices get weight w in the group. Unassign: they
// leave it (group -1: every group; all_vertices: every vertex, Blender's Clear). Select/Deselect: the vertices in the
// group (weight > 0). Each returns how many vertices changed.
uint32_t mesh_vgroup_assign(Mesh* m, int group, float w);
uint32_t mesh_vgroup_unassign(Mesh* m, int group, bool all_vertices);
uint32_t mesh_vgroup_select(Mesh* m, int group, bool select);
uint32_t mesh_vgroup_vert_count(const Mesh* m, int group); // vertices with weight > 0
// Vertex attributes (weights, shape key offsets) of a new vertex. mesh_dup_vert: a copy of vertex v (position, weights,
// shape keys; Blender's extrude). mesh_vert_interp: a new vertex at the blend of n vertices (weights summing to 1) with
// their weights and shape keys blended too (Blender's BM_data_interp_from_verts: loop cut, subdivide, bevel...).
// mesh_compact_verts: removes the vertices no face or loose edge uses (attributes kept, Edit Mode state too).
uint32_t mesh_dup_vert(Mesh* m, uint32_t v);
uint32_t mesh_vert_interp(Mesh* m, const uint32_t* src, const float* w, int n);
void mesh_compact_verts(Mesh* m);
// Shift+D in Edit Mode: copies of the selected vertices (weights, shape keys), faces (UVs, materials, shading) and edges
// (selected edges off the copied faces become loose edges); the copies become the selection. Returns the vertices added.
uint32_t mesh_duplicate_selected(Mesh* m);
// Ctrl+C in Edit Mode: the selected part as a mesh of its own (vertex groups and shape keys included; in Edit Mode the
// shapes the keys would have). Pasting is mesh_append, which brings the groups and keys of the source by name.
bool mesh_extract_selected(const Mesh* m, Mesh* out);
// Influences of each vertex (see Mesh.infl_*); valid until the weights or the vertex count change.
void mesh_update_influences(Mesh* m);

// Mesh picking: the selected faces (Edit Mode) go to the bone named bone, overriding the automatic regions ("" or
// NULL: back to automatic). Returns how many faces changed. mesh_pick_face_bone: the bone name a face is assigned to,
// NULL when automatic. mesh_pick_rename: assignments to old follow a renamed bone. mesh_pick_select: selects the faces
// assigned to bone (adds them to the selection); returns how many.
uint32_t mesh_pick_assign(Mesh* m, const char* bone);
const char* mesh_pick_face_bone(const Mesh* m, uint32_t f);
void mesh_pick_rename(Mesh* m, const char* old_name, const char* new_name);
uint32_t mesh_pick_select(Mesh* m, const char* bone);
uint32_t mesh_pick_face_count(const Mesh* m, const char* bone); // faces assigned to bone (NULL: to any bone)
// Sets face f to name (used by the file reader); false without memory.
bool mesh_pick_set_face(Mesh* m, uint32_t f, const char* bone);

// Seams (UV unwrap boundaries). Mark/Clear on the selected edges returns how many changed. The pairs form sets the
// seams of those vertex pairs (edges that don't exist are skipped). mesh_loop_edges: the edge of each loop (from its
// vertex to the next corner's), malloc'd, NULL without memory.
static inline bool mesh_edge_seam(const Mesh* m, uint32_t e) { return m->eflag && (m->eflag[e] & MESH_EDGE_SEAM); }
uint32_t mesh_mark_seams(Mesh* m, bool seam);
void mesh_set_seam_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n, bool seam);
uint32_t mesh_seam_count(const Mesh* m);
// Edge crease and bevel weight (0 when the arrays are missing). Set by vertex pairs (file readers; out-of-range or
// missing edges skipped) or on the selected edges (returns how many changed).
void mesh_set_edge_crease_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* values, uint32_t n);
void mesh_set_edge_bweight_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* values, uint32_t n);
float* mesh_edge_values(Mesh* m, bool crease); // the array, allocated (zeros) when missing; NULL without memory
uint32_t* mesh_loop_edges(const Mesh* m);
static inline uint32_t mesh_loop_next(const Mesh* m, uint32_t f, uint32_t l) {
    return l + 1 < m->face_start[f] + m->face_size[f] ? l + 1 : m->face_start[f];
}
// Smooth shading. Shade Smooth / Flat: every face (Object Mode) or the selected ones (Edit Mode, returns how many
// changed). Sharp edges: Mark / Clear on the selected edges (returns how many changed), or by vertex pairs (file
// readers). mesh_smooth_by_angle: Blender's Shade Smooth by Angle: every face smooth, the edges between faces more
// than angle apart marked sharp (keep_sharp: the marked ones stay, otherwise the others are cleared). After editing
// fflag, the sharp flags or auto smooth by hand, call mesh_shading_changed (render normals and fans).
static inline bool mesh_face_smooth(const Mesh* m, uint32_t f) { return m->fflag && (m->fflag[f] & MESH_FACE_SMOOTH); }
static inline bool mesh_edge_sharp(const Mesh* m, uint32_t e) { return m->eflag && (m->eflag[e] & MESH_EDGE_SHARP); }
void mesh_set_smooth(Mesh* m, bool smooth);
uint32_t mesh_set_smooth_selected(Mesh* m, bool smooth);
uint32_t mesh_smooth_face_count(const Mesh* m);
uint32_t mesh_mark_sharp(Mesh* m, bool sharp);
void mesh_set_sharp_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n, bool sharp);
uint32_t mesh_sharp_count(const Mesh* m);
void mesh_smooth_by_angle(Mesh* m, float angle, bool keep_sharp);
void mesh_set_auto_smooth(Mesh* m, bool on, float angle);
void mesh_shading_changed(Mesh* m);
MeshNormalsDomain mesh_normals_domain(const Mesh* m);
// The normal of every face corner as Blender computes it (face normals weighted by the corner angles over each fan;
// flat faces: the face normal), the same the render vertices carry. out: loop_count entries.
void mesh_corner_normals(const Mesh* m, vec3* out);
// Weighted Normal. mesh_wnormal_defaults: Blender's (Face Area, 50, 0.01); mesh_set_wnormal turns it on/off with
// the settings (the render normals follow). mesh_face_strength / mesh_set_face_strength_selected: the faces' strength
// for Face Influence (Edit Mode: the selected faces, returns how many changed).
void mesh_wnormal_defaults(MeshWeightedNormal* wn);
void mesh_set_wnormal(Mesh* m, const MeshWeightedNormal* wn);
static inline MeshFaceStrength mesh_face_strength(const Mesh* m, uint32_t f) {
    uint32_t b = m->fflag ? (m->fflag[f] & MESH_FACE_STRENGTH_MASK) >> MESH_FACE_STRENGTH_SHIFT : 0;
    return b == 1 ? MESH_STRENGTH_WEAK : (b == 2 ? MESH_STRENGTH_STRONG : MESH_STRENGTH_MEDIUM);
}
void mesh_set_face_strength(Mesh* m, uint32_t f, MeshFaceStrength s); // no shading update (file readers)
uint32_t mesh_set_face_strength_selected(Mesh* m, MeshFaceStrength s);
// The weighted corner normals of the current positions into the render vertices (mesh_update_positions calls it;
// fn: the face normals, NULL to compute them). Corners whose weighted normal vanishes keep the one they have.
void mesh_wnormal_apply(Mesh* m, const vec3* fn);
// Blender's custom normals (the "custom_normal" attribute, mesh_attr.h) onto the render vertices' normals, in the corner
// fan spaces of the current positions (they follow the deformation as in Blender). fn: the face normals, NULL: computed.
// Nothing without them, with the Weighted Normal on (it writes its own) or when the render vertices are not the corners.
void mesh_custom_normals_apply(Mesh* m, const vec3* fn);
bool mesh_has_custom_normals(const Mesh* m);
// Blender's safe_acos_approx (the corner angle weights of the normals; also on the GPU).
static inline float mesh_acos_approx(float x) {
    float f = x < 0.0f ? -x : x;
    float mm = f < 1.0f ? 1.0f - (1.0f - f) : 1.0f;
    float a = sqrtf(1.0f - mm) * (1.5707963267f + mm * (-0.213300989f + mm * (0.077980478f + mm * -0.02164095f)));
    return x < 0.0f ? 3.14159265358979f - a : a;
}

// Face of each loop, malloc'd (NULL without memory).
uint32_t* mesh_loop_faces(const Mesh* m);
void mesh_uv_changed(Mesh* m); // after editing UVs: the textured viewport, the UV Editor and the Rendered view follow
// The UV map: add (Blender's Add UV Map on a mesh without one: every face on the unit square, as Reset) or remove
// (no_uv, the UVs zeroed, pins and UV selection cleared). False when there was nothing to do. mesh_has_uv: the map
// exists.
bool mesh_uv_map_add(Mesh* m, const char* name);
bool mesh_uv_map_remove(Mesh* m);
static inline bool mesh_has_uv(const Mesh* m) { return m->uv && !m->no_uv; }
static inline const char* mesh_uv_name(const Mesh* m) { return m->uv_name[0] ? m->uv_name : "UVMap"; }

vec3 mesh_face_center(const Mesh* m, uint32_t f);
vec3 mesh_face_normal(const Mesh* m, uint32_t f);
// The face's n - 2 triangles as corner offsets + base (3 * (n - 2) entries): the fan from the first corner, or ear
// clipping when the face is concave (what mesh_rebuild draws and the render uses).
void mesh_face_triangles(const Mesh* m, uint32_t f, uint32_t base, uint32_t* out);
bool mesh_face_selected(const Mesh* m, uint32_t f);
// Edit Mode edge index: [0, edge_count) the face edges, then [edge_count, edge_count + loose_count) the loose ones
// (what edit_pick returns in Edge mode). mesh_edge_verts: false when e is out of range.
bool mesh_edge_verts(const Mesh* m, uint32_t e, uint32_t* a, uint32_t* b);
bool mesh_edge_selected(const Mesh* m, uint32_t e);

void mesh_select_all(Mesh* m, bool select);
void mesh_select_invert(Mesh* m);
void mesh_select_face(Mesh* m, uint32_t f, bool select);
// Blender's material slot Assign: the selected faces use the slot (rebuilds the mesh when any changed); returns how many
// changed. mesh_select_slot: the faces of the slot selected or deselected; returns how many faces have it.
uint32_t mesh_assign_slot_selected(Mesh* m, int slot);
uint32_t mesh_select_slot(Mesh* m, int slot, bool select);
uint32_t mesh_selected_vert_count(const Mesh* m);
uint32_t mesh_selected_edge_count(const Mesh* m);
uint32_t mesh_selected_face_count(const Mesh* m);
// The three counts at once, cached while the selection and the topology stay (the status bar asks every frame).
void mesh_selection_counts(const Mesh* m, uint32_t* verts, uint32_t* edges, uint32_t* faces);

// Deletes the selected elements of the given kind. Returns the number of faces removed.
uint32_t mesh_delete(Mesh* m, SelectMode mode);
// Removes the faces with remove[f] (their vertices stay; the attributes and sculpt data follow); call mesh_rebuild.
void mesh_remove_faces_where(Mesh* m, const bool* remove);

typedef enum ExtrudeResult { EXTRUDE_NONE = 0, EXTRUDE_REGION, EXTRUDE_EDGES, EXTRUDE_VERTS } ExtrudeResult;
// Extrude (E) as Blender's mesh.extrude_context in the given SelectMode: selected faces as a region, edges into
// quads, lone vertices into loose edges (vertex mode). The new geometry becomes the selection; for regions *normal
// receives their average normal (else zero). mesh_extrude is the vertex mode.
ExtrudeResult mesh_extrude_mode(Mesh* m, int select_mode, vec3* normal);
ExtrudeResult mesh_extrude(Mesh* m, vec3* normal);

// Ray in mesh space. Returns the hit parameter (or -1) and the hit face.
float mesh_ray_hit(const Mesh* m, vec3 ro, vec3 rd, uint32_t* face);

// Edge crease / bevel weight (0..1). Set: creates the array on first use; by vertex pairs for the file readers. Mark on
// the selected edges returns how many changed.
static inline float mesh_edge_crease(const Mesh* m, uint32_t e) { return m->ecrease && e < m->edge_count ? m->ecrease[e] : 0.0f; }
static inline float mesh_edge_bweight(const Mesh* m, uint32_t e) { return m->ebweight && e < m->edge_count ? m->ebweight[e] : 0.0f; }
void mesh_set_edge_crease(Mesh* m, uint32_t e, float v);
void mesh_set_edge_bweight(Mesh* m, uint32_t e, float v);
uint32_t mesh_mark_crease(Mesh* m, float v);
uint32_t mesh_mark_bweight(Mesh* m, float v);
// The edge between two vertices, UINT32_MAX when none (a scan of the edges: for files and tests).
uint32_t mesh_find_edge(const Mesh* m, uint32_t a, uint32_t b);
// The modifier stack's cache of a mesh (modifier_eval.c); NULL does nothing.
void mod_cache_free(struct ModCache* c);
// Creases (bweight false) or bevel weights of the edges between the vertex pairs (file readers); missing edges skipped.
void mesh_set_edge_value_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* vals, uint32_t n, bool bweight);

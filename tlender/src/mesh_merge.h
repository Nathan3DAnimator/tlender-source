// Merging vertices and meshes, without UI: Blender's Merge (M: At Center, At Cursor, Collapse, At First, At Last),
// Merge by Distance (with Unselected and Sharp Edges), Auto Merge Vertices (with Split Edges & Faces), Join (Ctrl+J)
// and Tlender's Merge Meshes (join + welding the seams between the parts).
//
// Everything ends in mesh_weld, Blender's weld_verts: each vertex maps to a kept one; faces drop their collapsed
// corners (the corner data of the last loop of each run stays), a face whose own corners merge across it is split
// first, faces left with fewer than 3 corners or with a corner twice die, a face that becomes the copy of another (the
// same cycle, either winding) dies too (untouched faces and earlier faces win), edges keep the flags of the edge that
// was already there (else of the first one mapped onto them), and the edges no face uses any more stay as loose edges
// with the vertices, as in Blender.
//
// The distance search (MergeFinder) is a spatial hash in parallel (tl_parallel_for) and a greedy pass in a fixed order:
// each vertex not yet taken takes the free ones within the distance of it (Blender's BLI_kdtree_calc_duplicates_fast:
// no chains, every merged vertex is within the distance of its target). The result does not depend on the threads.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

struct Scene;

// What the corners of the merged vertices do with their UVs.
typedef enum MergeUv {
    MERGE_UV_KEEP = 0, // each corner keeps its UV (Blender's default)
    MERGE_UV_AVERAGE,  // Blender's "UVs" option: the merged corners share one UV (per UV island for Collapse)
    MERGE_UV_CORRECT,  // each corner follows its vertex over the UV map of its own faces: the seams stay
    MERGE_UV_COUNT
} MergeUv;

typedef struct MergeWeldOptions {
    uint8_t uv;          // MergeUv (mesh_weld itself does KEEP and CORRECT; AVERAGE is prepared by the merge ops)
    bool mix_weights;    // vertex groups: the mean of the merged vertices (Blender keeps the target's)
    bool sharp_edges;    // the welded edges whose two sides were shaded apart get marked sharp (Blender's Sharp Edges
                         // keeps the custom normals; here the corner normals of the smooth shading)
    bool seams;          // the edges the weld joins (two edges into one) become UV seams
} MergeWeldOptions;

typedef struct MergeStats {
    uint32_t verts_removed;
    uint32_t faces_removed;
    uint32_t faces_split;  // faces split because their own corners merged (Blender's remdoubles_splitface)
    uint32_t loose_added;  // edges left without faces (kept as loose edges)
    uint32_t edges_split;  // Auto Merge's Split Edges & Faces: edges cut by a vertex lying on them
    uint32_t faces_cut;    // and faces cut along an edge across them
    double ms;
} MergeStats;

// Blender's weld_verts. target[v] == v keeps v, else v merges into target[v] (a kept vertex). final_co: where each
// kept vertex ends (indexed by vertex, NULL: where it is). Selection: a target is selected when any of its vertices
// was. Rebuilt. False without memory (the mesh unchanged).
bool mesh_weld(Mesh* m, const uint32_t* target, const vec3* final_co, const MergeWeldOptions* opt, MergeStats* st);

// --- Merge (M) -------------------------------------------------------------------------------------------------------

typedef enum MergeType {
    MERGE_AT_CENTER = 0, // the selected vertices into one at their median
    MERGE_AT_CURSOR,     // at the 3D cursor
    MERGE_COLLAPSE,      // each island of selected edges into one at its center
    MERGE_AT_FIRST,      // at the first selected vertex (selection history)
    MERGE_AT_LAST,       // at the last selected one
    MERGE_TYPE_COUNT
} MergeType;
const char* merge_type_name(int type); // msgid

typedef struct MergeOptions {
    uint8_t type;        // MergeType
    vec3 cursor;         // At Cursor: the 3D cursor in the mesh's space
    uint32_t first, last; // At First / At Last: the first and the last vertex of the selection history
    MergeWeldOptions weld;
} MergeOptions;
void merge_options_default(MergeOptions* o);
// The selected vertices merged as Blender's mesh.merge does: the survivor is the lowest selected index of each group
// (Blender's pointmerge), At First / At Last need first / last selected. Returns the vertices removed, -1 when the
// type can't run (nothing selected, no history).
int mesh_merge_selected(Mesh* m, const MergeOptions* opt, MergeStats* st);

// --- Distance ---------------------------------------------------------------------------------------------------------

// The order the greedy pass takes the points in: by index (the survivor is the lowest index of its group; the
// default) or the node order of Blender's balanced kd-tree (the same survivors as Blender's Merge by Distance).
typedef enum MergeOrder { MERGE_ORDER_INDEX = 0, MERGE_ORDER_BLENDER } MergeOrder;

// Points for the distance search. A point is co[i], or co[index[i]] with index (a subset).
typedef struct MergePoints {
    uint32_t count;
    const vec3* co;
    const uint32_t* index;  // NULL: point i is co[i]
    const uint8_t* keep;    // per point, NULL: 1 = a target only (never merged into another; Unselected, Auto Merge)
    const uint32_t* group;  // per point, NULL: points of one group never merge together (Merge Meshes: the objects)
    const vec3* normal;     // per point, NULL: pairs whose normals are more than max_angle apart don't merge
    float max_angle_cos;
} MergePoints;

// The points of a mesh a search uses, with the arrays it owns (kept by a modal across frames, so the finder reuses
// its pairs): By Distance (the selected vertices, or all with the unselected as targets only) and the seams (boundary
// vertices, their parts, their normals).
typedef struct MergeVertexSet {
    MergePoints pts;
    uint32_t* index;
    uint8_t* keep;
    uint32_t* group;
    vec3* normal;
    uint32_t* scratch;      // the solves' own (2 x count)
    uint32_t scratch_count;
} MergeVertexSet;
struct MergeSeamOptions;
bool merge_vertex_set_dist(MergeVertexSet* vs, const Mesh* m, bool unselected);
bool merge_vertex_set_seams(MergeVertexSet* vs, const Mesh* m, const uint32_t* part, const struct MergeSeamOptions* opt);
void merge_vertex_set_free(MergeVertexSet* vs);

typedef struct MergeFinder MergeFinder;
// slack: the pair list is built for slack x the distance and reused while the distance stays under it (a modal
// changing the distance every frame: 1.5-2), 1 for one-shot use.
MergeFinder* merge_finder_new(float slack);
void merge_finder_free(MergeFinder* f);
void merge_finder_reset(MergeFinder* f); // the points changed: the next solve rebuilds
// target[i] = i, or the point i merges into (a point whose target is itself). Returns how many points merge.
// dist 0: exactly equal positions only.
uint32_t merge_finder_solve(MergeFinder* f, const MergePoints* p, float dist, int order, uint32_t* target);
// The kd-tree order of n points (Blender's kdtree_balance), out[k] = the k-th point. False without memory.
bool merge_blender_order(const vec3* co, const uint32_t* index, uint32_t n, uint32_t* out);
// The vertex map a set gives (target as mesh_weld takes it, vert_count entries) and the end positions (final_co, may
// be NULL; center: each group at its mean). Returns how many vertices merge.
uint32_t merge_vertex_set_solve(MergeVertexSet* vs, const Mesh* m, MergeFinder* f, float dist, int order,
                                bool center, uint32_t* target, vec3* final_co);

typedef struct MergeDistOptions {
    float dist;           // Blender's 0.0001
    bool unselected;      // the selected vertices may merge into the unselected ones too (Blender's Unselected)
    bool center;          // each group ends at its mean (Blender: where the target is)
    uint8_t order;        // MergeOrder
    MergeWeldOptions weld;
} MergeDistOptions;
void merge_dist_options_default(MergeDistOptions* o);
// The vertex map By Distance makes (target as mesh_weld takes it, final_co the positions, may be NULL) without
// changing the mesh; finder reused when given (NULL: a temporary one). Returns how many vertices merge.
uint32_t mesh_merge_by_distance_plan(const Mesh* m, const MergeDistOptions* opt, MergeFinder* finder, uint32_t* target,
                                     vec3* final_co);
uint32_t mesh_merge_by_distance(Mesh* m, const MergeDistOptions* opt, MergeStats* st);

// Auto Merge Vertices (after a transform): the selected vertices merge into the unselected ones within dist (Blender's
// EDBM_automerge); with split, Blender's Split Edges & Faces too: a vertex left on an edge of the other side cuts it,
// and an edge left across a face (both ends on its border) cuts the face. Returns the vertices removed.
uint32_t mesh_auto_merge(Mesh* m, float dist, bool split, MergeStats* st);

// --- Meshes -----------------------------------------------------------------------------------------------------------

// Appends src to m, as Blender's Join: vertices moved by xf (src's space to m's), faces in their winding (Blender does
// not flip them for a negative scale), UVs (m gains the UV map src has), the slot of each face through slot_map (NULL:
// kept), smooth/sharp/seam flags, loose edges, vertex groups by name (the missing ones added) and the mesh picking
// faces by bone name. Not rebuilt (call mesh_rebuild). False without memory.
bool mesh_join_append(Mesh* m, const Mesh* src, mat4 xf, const uint16_t* slot_map, int slot_map_count);

// Welding the seams between parts (Join's option and Merge Meshes): vertices of different parts (part[v]) within dist
// merge; boundary_only: only vertices on open edges; max_angle (radians, >= pi: any): the two normals agree within it
// (welding two panels, not two surfaces back to back); center: at their mean.
typedef struct MergeSeamOptions {
    float dist;
    bool boundary_only;
    bool between_parts;   // only vertices of different parts (off: any two)
    bool center;
    float max_angle;
    MergeWeldOptions weld;
} MergeSeamOptions;
void merge_seam_options_default(MergeSeamOptions* o);
uint32_t mesh_merge_seams_plan(const Mesh* m, const uint32_t* part, const MergeSeamOptions* opt, MergeFinder* finder,
                               uint32_t* target, vec3* final_co);
uint32_t mesh_merge_seams(Mesh* m, const uint32_t* part, const MergeSeamOptions* opt, MergeStats* st);

// Join (Ctrl+J): the selected mesh objects into the active one, as Blender: the active's data first, the others in the
// scene's order, their vertices into the active's space, materials appended to the active's slots when missing (an
// object without materials brings an empty slot), vertex groups and UV maps by name, the children of the joined
// objects parented to the active (keeping their place), the joined objects removed. weld: the seams between the
// parts welded too (NULL: no). Returns how many objects joined (0: nothing to do); freed gets the mesh slots no
// object uses any more (the caller releases their GPU buffers and frees them), *freed_count their count.
typedef struct MergeJoinResult {
    int joined;
    uint32_t welded;
    int* freed;
    int freed_count;
} MergeJoinResult;
bool scene_join_objects(struct Scene* s, const MergeSeamOptions* weld, MergeJoinResult* r);

// Boundary vertices (on an edge of one face), per vertex 1/0, malloc'd (NULL without memory).
uint8_t* mesh_boundary_verts(const Mesh* m);
// Area-weighted vertex normals of the faces (out: vert_count entries).
void mesh_merge_vertex_normals(const Mesh* m, vec3* out);

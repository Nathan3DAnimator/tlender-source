// Mesh editing operators for hard surface modeling, as Blender's mesh.* operators (defaults, results): bevel, inset,
// loop cut, edge/vertex slide, knife cuts, bisect, bridge, fill, grid fill, dissolve, connect, rip, split, extrude
// variants, shrink/fatten, spin, poke, triangulate, tris to quads, subdivide, creases and bevel weights, LoopTools
// (circle, relax, space, flatten), Set Edge Flow, ring connect and the selection tools. No UI: each works on the
// selection of a mesh (the selection lives on the vertices) and keeps UVs, vertex groups, material slots, smooth
// shading, seams, sharp edges, creases and bevel weights. Every operator returns how many elements it made or changed
// (0: nothing to do; the mesh is then left as it was).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

// ---------------------------------------------------------------------------
// Bevel (Ctrl+B edges, Ctrl+Shift+B vertices; Blender's mesh.bevel)
// ---------------------------------------------------------------------------

#ifndef TL_BEVEL_OFFSET_TYPE // also in mesh_ops.h / modifier.h (the Bevel tool and modifier share it)
#define TL_BEVEL_OFFSET_TYPE
typedef enum BevelOffsetType { BEVEL_OFFSET = 0, BEVEL_WIDTH, BEVEL_DEPTH, BEVEL_PERCENT, BEVEL_ABSOLUTE } BevelOffsetType;
#endif
typedef enum BevelMiter { BEVEL_MITER_SHARP = 0, BEVEL_MITER_PATCH, BEVEL_MITER_ARC } BevelMiter;
typedef enum BevelFaceStrength { BEVEL_FS_NONE = 0, BEVEL_FS_NEW, BEVEL_FS_AFFECTED, BEVEL_FS_ALL } BevelFaceStrength;
typedef struct BevelParams {
    int offset_type;     // BevelOffsetType
    float offset;        // amount (meters), Width / Offset / Depth / Absolute
    float offset_pct;    // Percent
    int segments;        // 1..1000
    float profile;       // 0..1 superellipse shape, 0.5 = circle
    bool vertices;       // affect vertices (Ctrl+Shift+B) instead of edges
    bool clamp_overlap;  // the offsets stop where geometry would overlap
    bool loop_slide;     // the new vertices slide along unbeveled edges when possible
    bool mark_seam, mark_sharp;
    int material;        // slot of the new faces, -1: the adjacent face's
    bool harden_normals; // custom normals of the bevel faces as the flat neighbors (Weighted Normal + sharp marks here)
    int face_strength;   // BevelFaceStrength
    int miter_outer, miter_inner; // BevelMiter
    float spread;        // inner miter arc spread
    bool use_weights;    // the offset scaled by each edge's bevel weight (edges without weight are not beveled)
    // Quad Chamfer (3ds Max): only quads in the strips and at the corners. With an odd number of segments the middle
    // segment of every strip gets a loop down its middle, so the corners take a grid pattern (a corner of 3 edges
    // becomes 3 quads around a center vertex); the faces around keep their attributes (they may gain a vertex).
    bool quad;
    // How flat the segments lie (0: on the profile, Blender's; 1: on the straight chord, a flat chamfer with
    // segments). The UI shows it as Curvature = 1 - flat; the profile is the Tension.
    float flat;
} BevelParams;
void bevel_params_default(BevelParams* p);
uint32_t mesh_bevel(Mesh* m, const BevelParams* p);

// ---------------------------------------------------------------------------
// Unbevel / Unchamfer, chamfer <-> fillet, bevel width (MESHmachine; mesh_ops_unbevel.c)
// ---------------------------------------------------------------------------

// Unbevel: the selected faces of chamfers / bevels (strips of quads, with their corner patches) collapse back to the
// sharp edges and corners: every line across a strip (and every corner patch) becomes one vertex where the planes of
// the faces beside it meet (least squares, pulled toward the line's middle where the planes leave it free). The new
// sharp vertices are selected (so the sharp edges are). Returns how many vertices it made (0: nothing it can undo).
uint32_t mesh_unbevel(Mesh* m);
// What a selected bevel measures: its width (the mean chord across the strips, Blender's Width offset) and its
// segments (the mean number of edges across). False when the selection is not a bevel.
bool mesh_bevel_measure(const Mesh* m, float* width, int* segments);
// Rebevel: unbevel the selected bevel and bevel its sharp edges again with p (chamfer -> fillet: more segments; fillet
// -> chamfer: 1 segment; a new width). p->offset <= 0 keeps the measured width (as BEVEL_WIDTH), p->segments <= 0 the
// measured segments. Returns the new bevel's faces.
uint32_t mesh_rebevel(Mesh* m, const BevelParams* p);

// ---------------------------------------------------------------------------
// Inset (I; I again: individual faces; Blender's mesh.inset)
// ---------------------------------------------------------------------------

typedef struct InsetParams {
    float thickness, depth;
    bool use_boundary;        // the region's open edges are inset too
    bool use_even_offset;     // scale the offset for an even thickness
    bool use_relative_offset; // scale by the size of the neighbor faces
    bool use_edge_rail;       // slide along the region's edges
    bool use_outset;          // outwards
    bool use_select_inset;    // select the new inset faces (else the original ones)
    bool use_individual;      // each face on its own
    bool use_interpolate;     // UVs and weights interpolated
} InsetParams;
void inset_params_default(InsetParams* p);
uint32_t mesh_inset(Mesh* m, const InsetParams* p);

// ---------------------------------------------------------------------------
// Loop cut, edge and vertex slide
// ---------------------------------------------------------------------------

// Loop Cut and Slide (Ctrl+R; Blender's mesh.loopcut_slide): the edge ring through edge `edge` is cut `cuts` times
// at equal steps; then the new loop slides by `slide` (-1..1, 0 = centered; a single cut only). Smoothness bends the
// cuts outwards like Blender's (falloff Inverse Square). The new loop(s) become the selection.
typedef struct LoopCutParams {
    uint32_t edge;
    int cuts;
    float smoothness;
    float slide;       // Edge Slide factor of the single new loop
    bool even, flip;   // Edge Slide's Even / Flip
} LoopCutParams;
void loopcut_params_default(LoopCutParams* p);
uint32_t mesh_loopcut(Mesh* m, const LoopCutParams* p);
// The edges of the ring the cut would go through (the yellow preview): per edge 1; returns how many (0: no ring).
uint32_t mesh_loopcut_ring(const Mesh* m, uint32_t edge, uint8_t* ring);

// Edge Slide (G G with edges): the selected edge loops slide across the faces next to them. factor -1..1 moves each
// vertex toward the end of the edge on one side (positive) or the other; even: at the same distance as the vertex
// nearest the mouse; flip: from the other side. Vertex Slide (G G with one vertex): along the edge to `vertex_target`.
typedef struct SlideParams {
    float factor;
    bool even, flip, clamp;
} SlideParams;
uint32_t mesh_edge_slide(Mesh* m, const SlideParams* p);
// The sides of the slide at v (a selected vertex on a selected edge loop): where factor +1 takes it (far0) and -1 (far1),
// mesh space. The app turns them into the mouse direction on screen, so the slide follows the mouse whatever way the
// loop's edges run. False when v slides nowhere.
bool mesh_edge_slide_sides(const Mesh* m, uint32_t v, vec3* far0, bool* has0, vec3* far1, bool* has1);
uint32_t mesh_vertex_slide(Mesh* m, uint32_t target_vertex, float factor);

// ---------------------------------------------------------------------------
// Knife and bisect
// ---------------------------------------------------------------------------

// A knife cut, in mesh space: points on faces, edges or vertices, joined in order (Blender's knife: each segment cuts
// the faces it crosses). through: cut through the whole mesh (C), else only the faces the points lie on and those
// between them on the surface. The cut edges become the selection.
typedef enum KnifeHitKind { KNIFE_HIT_FACE = 0, KNIFE_HIT_EDGE, KNIFE_HIT_VERT } KnifeHitKind;
typedef struct KnifePoint {
    vec3 co;        // mesh space
    int kind;       // KnifeHitKind
    uint32_t index; // face, edge or vertex
} KnifePoint;
uint32_t mesh_knife_cut(Mesh* m, const KnifePoint* pts, int count, bool closed, vec3 view_dir, bool through);
// Bisect (Blender's mesh.bisect): the selection is cut by the plane through co with normal no; clear_inner removes
// what lies behind it, clear_outer what lies in front, fill closes the cut.
typedef struct BisectParams {
    vec3 co, no;
    bool fill, clear_inner, clear_outer;
    float threshold;
} BisectParams;
uint32_t mesh_bisect(Mesh* m, const BisectParams* p);

// ---------------------------------------------------------------------------
// Building and removing faces
// ---------------------------------------------------------------------------

typedef struct BridgeParams {
    int cuts;           // number_cuts
    int twist;          // twist_offset
    float smoothness;   // with cuts: the cut loops follow the faces next to the loops
    bool merge;         // use_merge: the loops merge instead of a bridge
    float merge_factor;
} BridgeParams;
void bridge_params_default(BridgeParams* p);
uint32_t mesh_bridge_loops(Mesh* m, const BridgeParams* p);
// Fill (F, Blender's mesh.edge_face_add): a face over the selected vertices (or the open edge loop they make).
uint32_t mesh_fill(Mesh* m);
// Grid Fill (Blender's mesh.fill_grid): a closed selected edge loop filled with a grid of quads.
typedef struct GridFillParams {
    int span;     // columns (0: automatic, as Blender's default)
    int offset;   // rotation of the grid's corners along the loop
} GridFillParams;
uint32_t mesh_grid_fill(Mesh* m, const GridFillParams* p);
// Dissolve: vertices (the faces around merge), edges (the two faces of each merge), faces (merged into one per region),
// limited (Blender's mesh.dissolve_limited: coplanar faces and straight edges under angle_limit).
uint32_t mesh_dissolve_verts(Mesh* m, bool face_split);
uint32_t mesh_dissolve_edges(Mesh* m, bool use_verts);
uint32_t mesh_dissolve_faces(Mesh* m, bool use_verts);
uint32_t mesh_dissolve_limited(Mesh* m, float angle_limit, bool use_boundaries);
// Connect Vertex Path (J, Blender's mesh.vert_connect_path): the selected vertices, in order, joined by cuts through
// the faces between them. order: the vertices in click order (n of them); NULL: the selected ones by index.
uint32_t mesh_connect_vert_path(Mesh* m, const uint32_t* order, uint32_t n);
// Rip (V): the selected vertices / edges are torn from the faces on one side (the side of point `side` in mesh space,
// Blender takes the mouse); the new copies become the selection.
uint32_t mesh_rip(Mesh* m, vec3 side_point, vec3 view_dir);
// Split (Y): the selected faces get their own vertices.
uint32_t mesh_split(Mesh* m);
// Separate (P): the faces of out_mask (per face 1) leave m into `out` (a new mesh with their vertices; out is reset).
typedef enum SeparateMode { SEPARATE_SELECTED = 0, SEPARATE_MATERIAL, SEPARATE_LOOSE } SeparateMode;
// Labels each face with a part: the selected faces (1) vs the rest (0), the material slot, or the connected piece.
// Returns how many parts (0 or 1: nothing to separate).
uint32_t mesh_separate_parts(const Mesh* m, int mode, uint32_t* part_of_face);
uint32_t mesh_separate_extract(Mesh* m, const uint32_t* part_of_face, uint32_t part, Mesh* out);
// Duplicate (Shift+D in Edit Mode): the selected faces (or edges) copied; the copies become the selection.
uint32_t mesh_duplicate(Mesh* m);

// ---------------------------------------------------------------------------
// Extrude variants, shrink/fatten, spin, poke, triangulate, subdivide
// ---------------------------------------------------------------------------

// Alt+E > Extrude Faces Along Normals (the region extruded then moved along the vertex normals by `offset`) and
// Extrude Individual Faces (each face on its own, along its normal).
uint32_t mesh_extrude_along_normals(Mesh* m, float offset, bool even);
uint32_t mesh_extrude_individual(Mesh* m, float offset);
// Shrink/Fatten (Alt+S): the selected vertices along their normals; even keeps an even thickness.
uint32_t mesh_shrink_fatten(Mesh* m, float value, bool even);
// The selected vertices' normals (the faces around each, weighted by corner angle) into nrm (vert_count).
void mesh_vertex_normals(const Mesh* m, vec3* nrm);
// Spin (Blender's mesh.spin): the selection turned around axis through center, `steps` copies over angle (radians)
// joined by faces; dupli: copies only.
typedef struct SpinParams {
    int steps;
    float angle;
    vec3 center, axis;
    bool dupli;
} SpinParams;
uint32_t mesh_spin(Mesh* m, const SpinParams* p);
// Poke Faces: a vertex at each selected face's center (raised by offset along its normal), joined to its corners.
uint32_t mesh_poke(Mesh* m, float offset);
// Triangulate (Ctrl+T, Beauty): the selected quads and n-gons. Tris to Quads (Alt+J): pairs of selected triangles
// whose normals and shape stay under the thresholds (radians) join.
uint32_t mesh_triangulate(Mesh* m);
uint32_t mesh_tris_to_quads(Mesh* m, float face_threshold, float shape_threshold);
// Subdivide (Blender's mesh.subdivide): each selected edge gets `cuts` vertices; quads with all edges cut become grids,
// others get the Inner Vert / straight-cut patterns. smoothness bends the new vertices along the vertex normals.
uint32_t mesh_subdivide(Mesh* m, int cuts, float smoothness);

// ---------------------------------------------------------------------------
// Edge data
// ---------------------------------------------------------------------------

// Edge Crease (Shift+E) / Edge Bevel Weight on the selected edges: set to value (0..1) or offset by it (Blender's
// transform adds the mouse amount to each edge's own value). Returns how many changed.
uint32_t mesh_edge_crease_set(Mesh* m, float value, bool relative);
uint32_t mesh_edge_bweight_set(Mesh* m, float value, bool relative);
// The value shown for the selection (the mean of the selected edges'), 0 without selected edges.
float mesh_edge_values_mean(const Mesh* m, bool crease);

// ---------------------------------------------------------------------------
// LoopTools, Set Edge Flow, ring connect
// ---------------------------------------------------------------------------

// Circle: each selected loop placed on its best-fit circle (regular: evenly spaced; radius 0: the fitted one).
uint32_t mesh_looptools_circle(Mesh* m, float influence, bool regular, float radius, bool flatten);
// Relax: each selected loop smoothed (iterations), keeping its ends.
uint32_t mesh_looptools_relax(Mesh* m, int iterations, bool regular);
// Space: the vertices of each selected loop spaced evenly along it.
uint32_t mesh_looptools_space(Mesh* m, float influence);
// Flatten: the selected vertices projected on their best-fit plane.
uint32_t mesh_looptools_flatten(Mesh* m, float influence);
// Set Edge Flow (EdgeFlow add-on): each selected edge loop's vertices moved onto the curve through the neighbor loops
// on both sides (tension, iterations).
uint32_t mesh_set_edge_flow(Mesh* m, float tension, int iterations);
// Connect (3ds Max / Maya's Swift Loop on a ring): every selected edge whose ring neighbors are selected gets `cuts`
// cuts, joined across the faces between them (a new loop through the selected ring).
uint32_t mesh_ring_connect(Mesh* m, int cuts);

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

typedef enum SimilarType {
    SIMILAR_NORMAL = 0, SIMILAR_AREA, SIMILAR_PERIMETER, SIMILAR_COPLANAR, SIMILAR_SIDES, SIMILAR_MATERIAL, SIMILAR_SMOOTH,
    SIMILAR_LENGTH, SIMILAR_DIRECTION, SIMILAR_FACES, SIMILAR_SEAM, SIMILAR_SHARP, SIMILAR_CREASE, SIMILAR_BWEIGHT,
    SIMILAR_VERT_NORMAL, SIMILAR_VERT_EDGES, SIMILAR_VERT_FACES, SIMILAR_COUNT
} SimilarType;
// Select Similar (Shift+G) in the select mode's domain: elements like any selected one by `type` within threshold.
uint32_t mesh_select_similar(Mesh* m, SelectMode mode, int type, float threshold);
uint32_t mesh_select_sharp_edges(Mesh* m, float sharpness); // edges whose faces meet at more than sharpness (rad)
uint32_t mesh_select_linked_flat(Mesh* m, float sharpness); // faces linked to the selected ones within sharpness
// Checker Deselect: every `nth` element along the selection (from the active / first selected) is deselected.
uint32_t mesh_select_checker(Mesh* m, SelectMode mode, int skip, int nth, int offset);
uint32_t mesh_select_grow(Mesh* m, bool face_step);   // Ctrl+Numpad +
uint32_t mesh_select_shrink(Mesh* m, bool face_step); // Ctrl+Numpad -
// Select Linked (Ctrl+L): everything connected to the selection; from vertex `pick` (L under the mouse) when not -1.
uint32_t mesh_ops_select_linked(Mesh* m, int64_t pick, bool deselect);
// Recalculate normals outside (Shift+N): faces of each connected piece wound consistently, pointing outwards.
uint32_t mesh_normals_make_consistent(Mesh* m, bool inside);
uint32_t mesh_flip_normals(Mesh* m);

// ---------------------------------------------------------------------------
// Edit Mode toolbar tools (mesh_ops_xform.c; Offset Edge Loop Cut in mesh_ops_cut.c)
// ---------------------------------------------------------------------------

// Offset Edge Loop Cut: new loops on both sides of the selected edges, `factor` (0..1) along the rail edges.
uint32_t mesh_offset_edge_loops(Mesh* m, float factor, bool cap_endpoint);

// Moving the selected vertices: Smooth (Blender's vertices_smooth: toward the mean of the edge neighbors, value =
// factor, `repeat` times, per axis), Randomize (transform.vertex_random: value = offset, uniform, normal, seed), Push/
// Pull (value = distance toward the center), To Sphere (value = 0..1 toward the mean distance from the center) and
// Shear (each vertex along shear_x by value times its distance from the center along shear_y). Mesh space.
typedef enum VertXformKind { VXF_SMOOTH = 0, VXF_RANDOMIZE, VXF_PUSH_PULL, VXF_TO_SPHERE, VXF_SHEAR } VertXformKind;
typedef struct VertXformParams {
    int kind; // VertXformKind
    float value;
    int repeat;
    bool axis[3];
    float uniform, normal;
    uint32_t seed;
    vec3 center, shear_x, shear_y;
} VertXformParams;
void vert_xform_params_default(VertXformParams* p, int kind);
uint32_t mesh_vert_xform(Mesh* m, const VertXformParams* p);

// Rip Edge (Extend Vertices, Alt+D): each selected vertex gets a new vertex inside one of its edges (its one selected
// edge, else the one pointing nearest the mouse ray, mesh space); the new vertices become the selection.
uint32_t mesh_rip_edge(Mesh* m, vec3 ray_o, vec3 ray_d);
// A new vertex at co inside edge a-b (every face using it gets the corner); it becomes the selection. Its index.
uint32_t mesh_split_edge_at(Mesh* m, uint32_t a, uint32_t b, vec3 co);

// Poly Build: what the mouse is over (an edge index counts face edges first, then the loose ones).
typedef enum PolyBuildKind { POLYBUILD_NONE = 0, POLYBUILD_VERT, POLYBUILD_EDGE, POLYBUILD_FACE } PolyBuildKind;
// Face at Cursor (Ctrl+click): over an edge a triangle to co (an edge of a triangle is split instead, making it a quad,
// with create_quads); over a vertex a quad with its two boundary (or wire) edges, else a new edge; elsewhere a lone
// vertex. The new vertex (selected) is returned.
uint32_t mesh_polybuild_face_at(Mesh* m, int kind, uint32_t idx, vec3 co, bool create_quads);
// Delete at Cursor (Shift+click): a face is deleted, a vertex dissolved.
uint32_t mesh_polybuild_delete_at(Mesh* m, int kind, uint32_t idx);

// ---------------------------------------------------------------------------
// Cut and topology tools of the market (MR-C: Maya's Multi-Cut / Target Weld / Connect, Cinema 4D's Close Polygon Hole
// and Stitch and Sew, 3ds Max's Smart Extrude). Multi-Cut and the loop insertion in mesh_ops_cut.c, the rest in
// mesh_ops_topo.c. Like the operators above, each returns how many elements it made or changed (0: nothing to do, the
// mesh left as it was) and keeps UVs, vertex groups, material slots and the face / edge flags.
// ---------------------------------------------------------------------------

// Multi-Cut (Maya): the points (vertices, points on edges, points inside faces) joined in order, each pair across the
// face they share (points inside a face between two of its boundary points make a path through it). When a pair
// shares no face the whole stroke is cut as the Knife does over the surface, seen along view_dir. Clicking vertices
// only connects them (Maya's Connect). The cut edges become the selection.
uint32_t mesh_multicut(Mesh* m, const KnifePoint* pts, int count, vec3 view_dir);
// The edge loop Multi-Cut inserts with Ctrl: through the quad ring of edge `edge`, at t (0..1) along each ring edge
// measured from the side of vertex `from` (one end of `edge`), kept parallel across the ring. The new loop is selected.
uint32_t mesh_insert_loop(Mesh* m, uint32_t edge, uint32_t from, float t);
// The preview of mesh_insert_loop: the segments of the new loop (pairs of points in seg, at most cap pairs). Returns
// how many segments. topo: the mesh's topology when the caller keeps one (NULL: built here). The preview functions
// below take it the same way (the struct is mesh_topo.h's MeshTopo).
struct MeshTopo;
uint32_t mesh_insert_loop_preview(const Mesh* m, const struct MeshTopo* topo, uint32_t edge, uint32_t from, float t,
                                  vec3 (*seg)[2], uint32_t cap);

// Close Polygon Hole (Cinema 4D): the open border (hole) through boundary edge `edge` closed. The border's vertices in
// the new face's order (its winding agrees with the faces around) into loop (at most cap); returns how many (0: not
// a boundary edge).
typedef enum HoleFill { HOLE_NGON = 0, HOLE_FAN, HOLE_GRID } HoleFill;
uint32_t mesh_hole_loop(const Mesh* m, const struct MeshTopo* topo, uint32_t edge, uint32_t* loop, uint32_t cap);
// Closes it: one n-gon, a fan of triangles around a new center vertex, or a grid of quads (Grid Fill: an even border).
// UVs of the new corners come from the faces around the border (the fan's center: their mean). The border and the new
// faces become the selection.
uint32_t mesh_close_hole(Mesh* m, uint32_t edge, int fill);

// Stitch and Sew (Cinema 4D): two open borders welded, dragging from boundary edge a to boundary edge b. The vertices
// pair up walking away from the two edges (two borders of one hole: toward each other) while the pairs stay about as
// far apart as the first ones; each pair welds at b's vertex (mode 0) or at the middle (mode 1).
typedef enum StitchMode { STITCH_TARGET = 0, STITCH_MIDDLE } StitchMode;
// The pairs (pa[i] of a's border with pb[i] of b's), at most cap; returns how many (0: not two boundary edges).
uint32_t mesh_stitch_pairs(const Mesh* m, const struct MeshTopo* topo, uint32_t edge_a, uint32_t edge_b, uint32_t* pa,
                           uint32_t* pb, uint32_t cap);
uint32_t mesh_stitch(Mesh* m, uint32_t edge_a, uint32_t edge_b, int mode);

// Target Weld (Maya): vertex src onto vertex dst, or edge src onto edge dst (its two ends onto the target's ends, the
// nearer pairing; a shared end stays). center: they meet in the middle. Edges are numbered as mesh_edge_verts (face
// edges, then the loose ones). Returns how many vertices were removed.
typedef enum TargetWeldKind { TWELD_VERT = 0, TWELD_EDGE } TargetWeldKind;
uint32_t mesh_target_weld(Mesh* m, int kind, uint32_t src, uint32_t dst, bool center);

// Connect (Maya / 3ds Max). Edges: every face holding two selected edges that don't touch gets `segments` new edges
// between them (slide moves them toward one side, -1..1; pinch spreads them, -1 all in the middle .. 1 at the ends),
// kept parallel across the ring. The selection lives on the vertices, so two opposite edges of a quad select all four:
// the ring starts at active_edge (the last edge clicked) and runs across the quads through the opposite edge; without
// it, faces with exactly two such edges (n-gons) start it, then any quad with an opposite pair (its first). Vertices:
// the selected vertices of each face that are not neighbors are joined across it. The new edges become the selection.
typedef enum ConnectMode { CONNECT_AUTO = 0, CONNECT_EDGES, CONNECT_VERTS } ConnectMode;
typedef struct ConnectParams {
    int segments;
    float slide, pinch;
    int mode;              // ConnectMode (AUTO: edges where a face has a pair, else vertices)
    uint32_t active_edge;  // MT_NONE (UINT32_MAX): none
} ConnectParams;
void connect_params_default(ConnectParams* p);
uint32_t mesh_connect(Mesh* m, const ConnectParams* p);

// Smart Extrude (3ds Max): the selected faces extruded by `distance` along `dir` (mesh space; zero: their mean normal).
// fuse: where the extrusion runs into the rest of the mesh it becomes a boolean, outward a union (it merges with what
// it touches), inward a difference (it cuts what it crosses, through a wall: a hole); with nothing crossed (or fuse
// off) it is the plain extrusion. The cap faces become the selection.
typedef struct SmartExtrudeParams {
    float distance;
    vec3 dir;
    bool fuse;
} SmartExtrudeParams;
uint32_t mesh_smart_extrude(Mesh* m, const SmartExtrudeParams* p);
// Whether that extrusion would cross the rest of the mesh (the boolean runs), without changing it.
bool mesh_smart_extrude_hits(const Mesh* m, const SmartExtrudeParams* p);

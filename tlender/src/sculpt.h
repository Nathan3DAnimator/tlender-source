// Sculpt Mode (Blender's sculpt, with ZBrush's polygroups, DynaMesh and subdivision levels): the data kept with a
// mesh (mask, face sets, hidden faces, multires levels), the session that sculpts it (a PBVH over its triangles: only
// the nodes a brush touches recompute normals, bounds and their draw buffers), the brushes, the tools and the
// settings. No UI and no GPU here (the renderer draws the session's nodes; app_sculpt.c drives it).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

struct Scene;
struct View3D;

// ---------------------------------------------------------------------------------------------------------------
// Data kept with the mesh (Mesh.sd): Blender's ".sculpt_mask", ".sculpt_face_set", ".hide_poly" attributes and the
// Multires data. Each array is valid only while its count matches the mesh's (code that rebuilds a mesh's faces
// without knowing them drops them, as Blender drops unknown attributes); sculpt_data_* keep them on the paths of
// mesh.c (adding, copying, compacting).
// ---------------------------------------------------------------------------------------------------------------
typedef struct MeshSculptData {
    float* mask;      // per vertex, 0..1 (1: masked, not sculpted)
    uint32_t mask_n, mask_cap;
    int32_t* fset;    // per face: the face set (1: the default one, as Blender's)
    uint32_t fset_n, fset_cap;
    uint8_t* hide;    // per face: hidden in Sculpt Mode (Blender's .hide_poly)
    uint32_t hide_n, hide_cap;
    int fset_seed;    // Blender's face_sets_color_seed: the colors of the face sets
    int fset_default; // face_sets_color_default: the face set drawn without a color
    float voxel_size; // Voxel Remesh (Blender's Mesh.remesh_voxel_size, 0.1) and its options
    float voxel_adaptivity;
    bool remesh_fix_poles, remesh_preserve_volume, remesh_preserve_mask, remesh_preserve_fsets;
    struct Multires* mr; // the subdivision levels (sculpt_multires.c), NULL; shared by undo steps (refcount)
    struct SculptLayers* layers; // I30: the sculpt layers (sculpt_layers.h), NULL; shared by undo steps (refcount)
    uint32_t revision;   // bumped on every change (the drawing and the files follow it)
} MeshSculptData;

MeshSculptData* sculpt_data_get(Mesh* m);          // created on first use (NULL without memory)
void sculpt_data_free(MeshSculptData* sd);
MeshSculptData* sculpt_data_copy(const MeshSculptData* sd, uint32_t verts, uint32_t faces);
// The arrays, NULL when missing or stale. *_ensure allocates them (zeros / face set 1 / visible).
float* sculpt_mask(const Mesh* m);
int32_t* sculpt_fsets(const Mesh* m);
uint8_t* sculpt_hide(const Mesh* m);
float* sculpt_mask_ensure(Mesh* m);
int32_t* sculpt_fsets_ensure(Mesh* m);
uint8_t* sculpt_hide_ensure(Mesh* m);
bool sculpt_any_hidden(const Mesh* m);
// mesh.c's hooks: a vertex / face was appended (index = count - 1), the vertices or faces were renumbered (remap[old] =
// new or UINT32_MAX; the new counts given), the vertex capacity grew.
void sculpt_data_vert_added(Mesh* m);
void sculpt_data_face_added(Mesh* m);
void sculpt_data_remap_verts(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count);
void sculpt_data_remap_faces(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count);
// Blender's face set color (BKE_paint_face_set_overlay_color_get): a hue from the id and the seed. rgb 0..1.
void sculpt_fset_color(int fset, int seed, float rgb[3]);

// ---------------------------------------------------------------------------------------------------------------
// Brushes and settings
// ---------------------------------------------------------------------------------------------------------------
typedef enum SculptBrushType {
    SB_DRAW = 0, SB_DRAW_SHARP, SB_CLAY, SB_CLAY_STRIPS, SB_CLAY_THUMB, SB_LAYER, SB_INFLATE, SB_BLOB, SB_CREASE,
    SB_SMOOTH, SB_FLATTEN, SB_FILL, SB_SCRAPE, SB_MULTIPLANE_SCRAPE, SB_PINCH, SB_GRAB, SB_ELASTIC_DEFORM,
    SB_SNAKE_HOOK, SB_THUMB, SB_POSE, SB_NUDGE, SB_ROTATE, SB_SLIDE_RELAX, SB_BOUNDARY, SB_CLOTH, SB_SIMPLIFY,
    SB_MASK, SB_DRAW_FACE_SETS, SB_DISPLACEMENT_ERASER, SB_DISPLACEMENT_SMEAR, SB_TOPOLOGY,
    SB_PAINT, // I31 Polypaint: paints the point color attribute (sculpt_polypaint_target)
    SB_COUNT
} SculptBrushType;

// Blender's falloff presets (eBrushCurvePreset) and a custom curve (points x, y in 0..1)
typedef enum SculptCurve {
    SCURVE_SMOOTH = 0, SCURVE_SMOOTHER, SCURVE_SPHERE, SCURVE_ROOT, SCURVE_SHARP, SCURVE_LINEAR, SCURVE_SHARPER,
    SCURVE_INVSQUARE, SCURVE_CONSTANT, SCURVE_CUSTOM, SCURVE_COUNT
} SculptCurve;
typedef enum SculptStroke {
    SSTROKE_SPACE = 0, SSTROKE_DOTS, SSTROKE_DRAG_DOT, SSTROKE_AIRBRUSH, SSTROKE_ANCHORED, SSTROKE_LINE, SSTROKE_COUNT
} SculptStroke;
typedef enum SculptFalloffShape { SFALL_SPHERE = 0, SFALL_PROJECTED } SculptFalloffShape;
typedef enum SculptTexMap { STEX_VIEW_PLANE = 0, STEX_AREA_PLANE, STEX_TILED, STEX_RANDOM, STEX_COUNT } SculptTexMap;
// Auto-masking (Blender's): only the part under the brush, its face set, away from the mesh's or face sets'
// boundaries, by cavity, by the view or area normal.
typedef enum SculptAutomask {
    SAM_TOPOLOGY = 1, SAM_FACE_SETS = 2, SAM_BOUNDARY = 4, SAM_FSET_BOUNDARY = 8, SAM_CAVITY = 16, SAM_VIEW_NORMAL = 32,
    SAM_AREA_NORMAL = 64, SAM_CAVITY_INVERT = 128
} SculptAutomask;
typedef enum SculptPoseDeform { SPOSE_ROTATE_TWIST = 0, SPOSE_SCALE_TRANSLATE, SPOSE_SQUASH_STRETCH } SculptPoseDeform;
typedef enum SculptElasticDeform { SELASTIC_GRAB = 0, SELASTIC_BISCALE, SELASTIC_TRISCALE, SELASTIC_SCALE, SELASTIC_TWIST } SculptElasticDeform;
typedef enum SculptBoundaryDeform {
    SBOUND_BEND = 0, SBOUND_EXPAND, SBOUND_INFLATE, SBOUND_GRAB, SBOUND_TWIST, SBOUND_SMOOTH
} SculptBoundaryDeform;
typedef enum SculptClothDeform {
    SCLOTH_DRAG = 0, SCLOTH_PUSH, SCLOTH_PINCH_POINT, SCLOTH_PINCH_PERP, SCLOTH_INFLATE, SCLOTH_GRAB, SCLOTH_EXPAND,
    SCLOTH_SNAKE_HOOK
} SculptClothDeform;
typedef enum SculptSlideDeform { SSLIDE_DRAG = 0, SSLIDE_PINCH, SSLIDE_EXPAND } SculptSlideDeform;

#define SCULPT_CURVE_POINTS 8

typedef struct SculptBrush {
    float radius;          // pixels (Blender's 50)
    float unprojected;     // scene units when size_scene (Lock Radius: Scene)
    bool size_scene;
    float strength;        // 0..1 (some brushes up to 10, as Blender)
    bool invert;           // Direction: subtract / deepen / contrast... (Ctrl inverts while held)
    uint8_t curve;         // SculptCurve
    uint8_t curve_n;
    float curve_pts[SCULPT_CURVE_POINTS][2];
    float hardness;        // 0..1: the falloff starts this far from the center
    uint8_t stroke;        // SculptStroke
    float spacing;         // % of the diameter (Blender's 10)
    float rate;            // airbrush seconds between dabs
    bool space_atten;      // adjust the strength to the spacing (Blender's Adjust Strength for Spacing)
    bool stabilize;        // Stabilize Stroke (lazy mouse)
    float stab_radius;     // pixels
    float stab_factor;     // 0..1
    bool pressure_size, pressure_strength;
    uint8_t falloff_shape; // SculptFalloffShape
    bool frontface;        // only the faces facing the view
    float normal_radius;   // area normal sampling radius (factor of the radius; 0.5)
    float plane_offset;    // -2..2 (clay, flatten...)
    bool plane_trim_on;
    float plane_trim;      // 0..1
    float autosmooth;      // 0..1 smooth applied after each dab
    float tip_roundness;   // clay strips: 0 square .. 1 round
    float tip_scale_x;     // clay strips: the square's width
    float crease_pinch;    // crease: pinch factor
    float multiplane_angle;
    bool original_normal, original_plane;
    float pose_offset;     // pose: how far beyond the radius its origin is
    int pose_smooth;       // pose: smoothing iterations of the weights
    int pose_segments;     // pose: IK segments (1..)
    uint8_t pose_deform;   // SculptPoseDeform
    uint8_t elastic_deform;// SculptElasticDeform
    float elastic_volume;  // poisson ratio 0..0.9 (volume preservation)
    float snake_rake;      // snake hook: rake factor
    uint8_t boundary_deform; // SculptBoundaryDeform
    float boundary_offset; // boundary: falloff offset
    uint8_t cloth_deform;  // SculptClothDeform
    float cloth_mass, cloth_damping, cloth_gravity;
    float cloth_sim_limit; // simulation area (factor of the radius)
    uint8_t slide_deform;  // SculptSlideDeform
    int smear_mode;        // displacement smear: 0 drag, 1 pinch, 2 expand
    int mask_tool;         // mask: 0 draw, 1 smooth
    uint32_t automask;     // SculptAutomask (the brush's, or'ed with the settings')
    // texture (alpha)
    char tex_path[1024];   // image file or "" (none); a built-in procedural when tex_proc > 0
    int tex_proc;          // 0 image, 1 noise, 2 rings, 3 dots
    uint8_t tex_map;       // SculptTexMap
    float tex_scale, tex_angle; // degrees
    float tex_offset[2];
} SculptBrush;

#define SCULPT_RADIAL_MAX 64

typedef enum SculptDetailType { SDET_RELATIVE = 0, SDET_CONSTANT, SDET_BRUSH, SDET_MANUAL } SculptDetailType;
typedef enum SculptRefine { SREFINE_SUBDIVIDE = 0, SREFINE_COLLAPSE, SREFINE_BOTH } SculptRefine;

// Sculpt tool settings (Blender's ToolSettings.sculpt and the active brush per tool), kept with the scene.
typedef struct SculptSettings {
    int tool;              // SculptBrushType of the active brush
    SculptBrush brush[SB_COUNT];
    uint8_t symmetry;      // bits X 1, Y 2, Z 4 (Blender's mesh symmetry, default X)
    bool sym_feather;      // Symmetry Feathering
    int radial[3];         // radial symmetry count per axis (1 = off)
    // Dyntopo (Blender's defaults: Relative detail 12 px, Constant 3, Brush 25%, Subdivide Collapse)
    bool dyntopo;
    uint8_t detail_type;   // SculptDetailType
    float detail_px;
    float detail_resolution;
    float detail_percent;
    uint8_t refine;        // SculptRefine
    uint32_t automask;     // SculptAutomask of the tool settings
    float cavity_factor;
    // Overlays (Blender's Viewport Overlays > Sculpt)
    bool show_mask, show_fsets;
    float mask_opacity, fset_opacity;
    // Gestures (Trim/Line): Difference / Union / Join, the depth from the surface or the view
    int trim_mode;         // 0 difference, 1 union, 2 join
    int trim_orient;       // 0 view, 1 surface
    bool trim_from_surface;
    float trim_depth;      // 0 = through the whole mesh
    float filter_strength; // Mesh Filter
    int filter_type;
    int filter_axes;       // bits XYZ
    int filter_space;      // 0 local, 1 world, 2 view
    float expand_falloff;
    int unused;
    // I31 Polypaint (not in the "sculptset" line: the color in the file's optional "polypaint" line, show_color is
    // runtime): the Paint brush's color (linear RGB, white) and the vertex colors shown on the sculpted mesh
    float paint_color[3];
    bool show_color;
} SculptSettings;

// I31 Polypaint: the point color attribute the Paint brush writes (the active color attribute when it is on the points,
// else one made named "Color" and made active, white). NULL without memory.
float* sculpt_polypaint_target(struct Mesh* m);
// The color shown on the sculpted mesh (the active color attribute on the points), NULL: none.
const float* sculpt_polypaint_colors(const struct Mesh* m);
// I31 Selection Sets (ZBrush's saved visibility): each set is a face attribute "selset_<name>" (1 in the set), so the
// undo, the topology functions and the files keep it. Save: the visible faces of Sculpt Mode (all when none hidden);
// show: only the set's faces visible; mask: everything outside the set masked. The names into out (up to cap),
// returns the count.
#define SCULPT_SELSET_PREFIX "selset_"
bool sculpt_selset_save(struct Mesh* m, const char* name);
bool sculpt_selset_show(struct Mesh* m, const char* name);
bool sculpt_selset_mask(struct Mesh* m, const char* name);
bool sculpt_selset_remove(struct Mesh* m, const char* name);
int sculpt_selset_list(const struct Mesh* m, char (*out)[64], int cap);

void sculpt_brush_defaults(SculptBrush* b, int type); // Blender 5.x's essentials brush of that type
void sculpt_settings_defaults(SculptSettings* s);
const char* sculpt_brush_name(int type);              // msgid
const char* sculpt_brush_id(int type);                // stable name ("draw", "clay_strips"...) for files and favorites
int sculpt_brush_from_id(const char* id);
// Blender's BKE_brush_curve_strength: the falloff of a point at distance d of a brush of radius r.
float sculpt_curve_strength(const SculptBrush* b, float d, float r);

// ---------------------------------------------------------------------------------------------------------------
// The session (a PBVH over the mesh's triangles)
// ---------------------------------------------------------------------------------------------------------------
enum {
    SNF_REDRAW = 1,      // positions, normals or mask changed: the draw buffer is refilled
    SNF_REBUILD = 2,     // triangles, face sets or hidden faces changed: the draw lists are rebuilt
    SNF_NORMALS = 4,     // normals to recompute
    SNF_BOUNDS = 8,      // bounds to recompute
    SNF_STROKE = 16,     // touched by the current stroke (the stroke's undo and original data)
};

typedef struct SculptNode {
    vec3 bmin, bmax;
    int child, child2;    // the two children, -1 for a leaf
    uint32_t range_lo, range_hi; // building: its triangles in the build order
    int parent;
    // leaves
    uint32_t* tris;       // its triangles
    uint32_t tri_count, tri_cap;
    uint32_t* verts;      // the vertices it owns (each vertex belongs to one leaf)
    uint32_t vert_count, vert_cap;
    uint32_t flags;       // SNF_*
    uint32_t draw_serial; // bumped by every change the drawing shows
    uint32_t list_serial; // bumped when the draw lists must be rebuilt
    uint32_t stroke;      // the stroke whose original data it holds
    // Draw lists (sculpt_node_draw_lists): the local vertices (a vertex once per face set / flat flag, so face sets
    // and flat faces draw with hard edges), their color word and the visible triangles' local indices.
    uint32_t* dverts;
    uint32_t* dcolor;     // rgb face set color (or 255,255,255) | flat << 24
    uint32_t dvert_count;
    uint32_t* didx;
    uint32_t didx_count;
    uint32_t dlists;      // the list_serial they were built for (0: none)
    // GPU (the renderer's): its ranges in the session's vertex and index pools (vertices, indices; cap 0: none) and
    // the serials uploaded
    uint32_t gpu_voff, gpu_vcap, gpu_ioff, gpu_icap, gpu_icount;
    uint32_t gpu_draw, gpu_list;
} SculptNode;

typedef struct SculptSession {
    Mesh* m;
    int object;
    bool dyntopo;            // dynamic topology on: the mesh is all triangles, the PBVH is edited in place
    bool tri_alias;          // tri points at the mesh's loops (dyntopo): not freed
    uint32_t leaf_limit;
    // triangles: corners, owning face (faces = triangles with dyntopo), leaf and place in its list
    uint32_t (*tri)[3];
    uint32_t* tri_face;
    uint32_t* tri_leaf;
    uint32_t* tri_slot;
    vec3* tri_nor;
    uint32_t tri_count, tri_cap;
    uint8_t* tri_dead;       // dyntopo: removed triangles (reused)
    uint32_t* free_tris;
    uint32_t free_tri_count, free_tri_cap;
    // vertices: owning leaf, place, normal, flags; the stroke's original position/normal
    uint32_t* vert_leaf;
    uint32_t* vert_slot;
    vec3* vnor;
    uint8_t* vflag;          // SVF_*
    vec3* orig_co;
    vec3* orig_no;
    float* orig_mask;
    float* layer;            // Layer brush: the height reached in this stroke
    uint32_t vert_cap;
    uint32_t vert_count;     // the mesh's vertex count the arrays were made for
    // adjacency: the triangles of each vertex (CSR when static, corner lists with dyntopo) and its neighbors
    uint32_t* vt_start;
    uint32_t* vt;
    uint32_t* vv_start;
    uint32_t* vv;
    uint32_t* corner_next;   // dyntopo: per corner (3 * tri + k), the next corner of the same vertex
    uint32_t* vert_corner;   // dyntopo: per vertex, its first corner
    // the tree
    SculptNode* nodes;
    int node_count, node_cap;
    int root;
    uint32_t stroke;         // the current stroke's id (0: none)
    uint32_t serial;         // bumped on every change (hashes of the Rendered view, the mesh's)
    bool topo_dirty;         // dyntopo changed triangles since the last sync to the mesh
    uint32_t tree_id;        // a new one for every tree built (the renderer's GPU pools start over)
    double build_ms;
} SculptSession;

// SVF_SHARED: the vertex is in triangles of more than one leaf (its normal changing redraws the others)
enum { SVF_BOUNDARY = 1, SVF_FSET_BOUNDARY = 2, SVF_CORNER = 4, SVF_TOUCHED = 8, SVF_DEAD = 16, SVF_HIDDEN = 32, SVF_SHARED = 64 };
// Blender's paint_stroke_integrate_overlap: the strength factor of a spaced stroke's overlapping dabs.
float sculpt_overlap_factor(const SculptBrush* b);

// Builds the session for mesh m (the mesh object `object`): the triangles, the tree, the normals. reorder: the mesh's
// vertices and faces are first sorted along the tree (coherent memory for the brushes, the GPU uploads and the undo
// blocks; one change of the mesh's order). Returns NULL without memory.
SculptSession* sculpt_session_create(Mesh* m, int object, bool reorder);
void sculpt_session_free(SculptSession* ss);
// The mesh's own derived data follow the session (stroke end, leaving the mode): the moved vertices' partial update,
// or the whole mesh after dyntopo.
void sculpt_session_sync_mesh(SculptSession* ss);
// After an undo or redo restored the mesh: same topology (the changed vertex blocks marked, NULL: everything) or a new
// one (the session is rebuilt).
void sculpt_session_restored(SculptSession* ss, const uint8_t* vert_blocks, uint32_t block_verts);
// Leaves whose bounds meet a sphere (center, radius) in mesh space, or a projected cylinder (axis dir) when dir is
// given; returns how many (into out, up to cap; more: cap + 1).
int sculpt_nodes_in_sphere(const SculptSession* ss, vec3 center, float radius, const vec3* dir, int* out, int cap);
// The nearest visible triangle hit by a ray in mesh space: distance along rd (rd unit), -1 when none; the point,
// the face normal and the triangle.
float sculpt_raycast(const SculptSession* ss, vec3 ro, vec3 rd, vec3* hit, vec3* normal, uint32_t* tri, bool original);
// After positions/mask changed in the flagged leaves: normals, bounds and the draw serials (the others untouched).
void sculpt_update(SculptSession* ss);
void sculpt_mark_all(SculptSession* ss, uint32_t flags);
void sculpt_mark_verts(SculptSession* ss, const uint32_t* verts, uint32_t n, uint32_t flags);
// Builds a leaf's draw lists when their serial changed (the renderer calls it).
void sculpt_node_draw_lists(SculptSession* ss, int node);
// The number of vertices / triangles shown (hidden ones excluded), for the status bar.
uint32_t sculpt_visible_tris(const SculptSession* ss);
static inline bool sculpt_node_leaf(const SculptNode* n) { return n->child < 0; }
// Vertex neighbors (the edges) and triangles: up to cap into out, the count returned (more than cap: cap).
uint32_t sculpt_vert_neighbors(const SculptSession* ss, uint32_t v, uint32_t* out, uint32_t cap);
uint32_t sculpt_vert_tris(const SculptSession* ss, uint32_t v, uint32_t* out, uint32_t cap);
// A vertex is visible when one of its faces is.
bool sculpt_vert_visible(const SculptSession* ss, uint32_t v);
int32_t sculpt_vert_fset(const SculptSession* ss, uint32_t v); // the face set of its first face
// The stroke's original data of a leaf (saved the first time the stroke touches it).
void sculpt_node_save_orig(SculptSession* ss, int node);

// ---------------------------------------------------------------------------------------------------------------
// Strokes
// ---------------------------------------------------------------------------------------------------------------
// The view a stroke sees: the object's matrix and the 3D view's projection (mesh space is the object's).
typedef struct SculptView {
    mat4 obj, obj_inv;       // object -> world and back
    mat4 viewproj;           // world -> clip
    vec3 eye;                // world
    vec3 view_dir;           // world, unit (from the eye into the scene; ortho: the view axis)
    bool ortho;
    float vx, vy, vw, vh;    // the viewport (pixels)
} SculptView;
bool sculpt_view_project(const SculptView* v, vec3 p_world, float* sx, float* sy);
void sculpt_view_ray(const SculptView* v, float sx, float sy, vec3* ro_world, vec3* rd_world);
// Mesh-space pixel size at a mesh-space point.
float sculpt_view_pixel_size(const SculptView* v, vec3 p_mesh);

struct SculptPass;

typedef struct SculptStrokeState {
    bool active;
    int type;                // the brush's type (SB_SMOOTH while Shift smooths)
    SculptBrush b;           // its settings at the start
    bool invert;             // Ctrl: the brush's other direction
    uint32_t id;             // the session's stroke id
    int dabs;
    // in mesh space: the first dab, the last one and the movement since (grab-like brushes)
    vec3 start_location, start_normal, last_location;
    vec3 grab_total;
    float start_radius;
    vec3 start_area_normal;  // Original Normal brushes keep the first dab's plane
    bool have_area_normal;
    int32_t fset;            // Draw Face Sets: the face set drawn; face set auto-masking: the one under the start
    uint32_t start_vert;     // the vertex under the start (pose, boundary, expand, topology auto-masking)
    uint32_t seed;           // random texture mapping
    float tex_rand_angle;
    float tex_rand_off[2];
    // Per symmetry pass: what grab-like brushes computed at the start (nodes, factors, pivots)
    struct SculptPass* pass;
    int pass_count;
    uint32_t* stamp;         // per vertex: flood fills (topology auto-masking, pose, boundary)
    uint32_t stamp_id, stamp_cap;
    float* automask_static;  // boundary / face set boundary auto-masking (per vertex, computed at the start)
    uint32_t automask_cap;
} SculptStrokeState;

// One dab of the brush at a mesh-space location (normal, radius in mesh units) with pressure: what the stroke code
// calls at each step, and what the tests call directly. Symmetry runs inside it (settings), as do the nodes' updates.
typedef struct SculptDab {
    vec3 location;           // mesh space, on the surface (grab-like brushes: where the grabbed point is now)
    vec3 normal;             // the surface normal there (mesh space)
    float radius;            // mesh units
    float pressure;          // 0..1
    vec3 delta;              // mesh-space movement since the last dab (grab-like brushes)
    vec3 view_dir;           // mesh space, unit (frontface, projected falloff, view plane textures)
    float pixel_size;        // mesh units per pixel there (dyntopo's relative detail)
    float angle;             // Rotate: radians since the start
    float detail;            // dyntopo's edge length for this dab (sculpt_detail_size), 0: none
} SculptDab;

void sculpt_stroke_begin(SculptSession* ss, SculptStrokeState* st, const SculptSettings* set, int type, bool invert,
                         bool smooth);
void sculpt_stroke_dab(SculptSession* ss, SculptStrokeState* st, const SculptSettings* set, const SculptDab* d);
void sculpt_stroke_end(SculptSession* ss, SculptStrokeState* st);
// The radius of dyntopo's edges for a dab (Relative / Constant / Brush detail).
float sculpt_detail_size(const SculptSettings* set, const SculptDab* d, float object_scale);

// ---------------------------------------------------------------------------------------------------------------
// Tools (sculpt_tools.c): mask, face sets, visibility, filters, gestures, expand. Each works on the session and
// marks what changed; the app pushes one undo step.
// ---------------------------------------------------------------------------------------------------------------
typedef enum SculptMaskOp {
    SMASK_CLEAR = 0, SMASK_FILL, SMASK_INVERT, SMASK_SMOOTH, SMASK_SHARPEN, SMASK_GROW, SMASK_SHRINK,
    SMASK_CONTRAST_UP, SMASK_CONTRAST_DOWN, SMASK_FROM_CAVITY, SMASK_FROM_FSET, SMASK_RANDOM_PER_FSET
} SculptMaskOp;
uint32_t sculpt_mask_op(SculptSession* ss, int op, int fset);
typedef enum SculptFsetCreate { SFSET_FROM_MASK = 0, SFSET_FROM_VISIBLE, SFSET_FROM_SELECTION, SFSET_BY_LOOSE, SFSET_BY_NORMALS, SFSET_BY_MATERIAL, SFSET_BY_UV_SEAMS, SFSET_BY_SHARP } SculptFsetCreate;
uint32_t sculpt_fset_create(SculptSession* ss, int mode, float angle);
int sculpt_fset_next_id(const SculptSession* ss); // max + 1
uint32_t sculpt_fset_init_all(SculptSession* ss); // every face to 1
uint32_t sculpt_fset_randomize_colors(SculptSession* ss);
uint32_t sculpt_fset_grow(SculptSession* ss, int fset, bool grow);
// Visibility: hide the face set (show_others false) or every other one (isolate), show everything, invert, hide the
// masked part.
typedef enum SculptHideOp { SHIDE_FSET = 0, SHIDE_ISOLATE_FSET, SHIDE_SHOW_ALL, SHIDE_INVERT, SHIDE_MASKED, SHIDE_UNMASKED } SculptHideOp;
uint32_t sculpt_hide_op(SculptSession* ss, int op, int fset);
// Mesh Filter (Blender's): applied from the stroke's original positions with strength (the modal moves it).
typedef enum SculptFilter {
    SFILTER_SMOOTH = 0, SFILTER_SCALE, SFILTER_INFLATE, SFILTER_SPHERE, SFILTER_RANDOM, SFILTER_RELAX,
    SFILTER_RELAX_FSETS, SFILTER_SURFACE_SMOOTH, SFILTER_SHARPEN, SFILTER_ENHANCE_DETAILS, SFILTER_ERASE_DISPLACEMENT,
    SFILTER_COUNT
} SculptFilter;
const char* sculpt_filter_name(int type);
void sculpt_filter_begin(SculptSession* ss, SculptStrokeState* st);
void sculpt_filter_apply(SculptSession* ss, SculptStrokeState* st, int type, float strength, int axes, int space,
                         mat4 obj, int iterations);
// Gestures: a shape on the screen (a box or a lasso, in pixels) seen through the view.
typedef enum SculptGestureOp { SGEST_MASK = 0, SGEST_UNMASK, SGEST_HIDE, SGEST_SHOW, SGEST_FSET, SGEST_TRIM, SGEST_LINE_PROJECT } SculptGestureOp;
uint32_t sculpt_gesture_apply(SculptSession* ss, const SculptView* v, const float (*pts)[2], int n, int op,
                              const SculptSettings* set, bool front_only);
// Line Project: the vertices on one side of the line (a, b in pixels) flattened onto the line's plane.
uint32_t sculpt_line_project(SculptSession* ss, const SculptView* v, float ax, float ay, float bx, float by);
// Expand (Blender's sculpt.expand): from a vertex by topology / geodesic / normals distance, up to a fraction of the
// largest distance; the mask (or a face set) follows.
typedef enum SculptExpandTarget { SEXPAND_MASK = 0, SEXPAND_FSET } SculptExpandTarget;
typedef enum SculptExpandFalloff { SEXPAND_GEODESIC = 0, SEXPAND_TOPOLOGY, SEXPAND_NORMALS, SEXPAND_SPHERICAL } SculptExpandFalloff;
typedef struct SculptExpand {
    int target, falloff;
    uint32_t origin;
    float* dist;            // per vertex, 0..1 (normalized)
    float* saved_mask;
    int32_t* saved_fset;
    int fset;               // the face set being grown
    bool invert;
} SculptExpand;
bool sculpt_expand_begin(SculptSession* ss, SculptExpand* e, uint32_t origin, int target, int falloff);
void sculpt_expand_update(SculptSession* ss, SculptExpand* e, float amount, bool invert);
void sculpt_expand_end(SculptSession* ss, SculptExpand* e, bool confirm);
// The vertex nearest to a mesh-space point (on the triangle tri).
uint32_t sculpt_tri_nearest_vert(const SculptSession* ss, uint32_t tri, vec3 p);

// ---------------------------------------------------------------------------------------------------------------
// Remesh, dynamic topology, multires (sculpt_remesh.c, sculpt_dyntopo.c, sculpt_multires.c)
// ---------------------------------------------------------------------------------------------------------------
// Voxel Remesh (Blender's, ZBrush's DynaMesh): the mesh's volume at voxel_size into a new quad mesh, with the mask
// and face sets reprojected and the volume kept when asked. The mesh is replaced (rebuilt); false when the result is
// empty or too big (voxels beyond the limit).
bool sculpt_voxel_remesh(Mesh* m, float voxel_size, bool preserve_volume, bool keep_mask, bool keep_fsets,
                         char* err, int err_cap);
// Estimated voxel count of a remesh (the dialog's warning), from the bounds.
double sculpt_voxel_estimate(const Mesh* m, float voxel_size);

// Dyntopo: enable triangulates the mesh (UVs and shape keys can't follow: Blender asks the same); the session's
// tree is then edited in place by every dab (edges split longer than the detail, collapsed shorter than 0.4 of it).
bool sculpt_dyntopo_enable(SculptSession* ss, char* err, int err_cap);
void sculpt_dyntopo_disable(SculptSession* ss);
// One dab's topology update around center (mesh space) within radius, detail edge length.
uint32_t sculpt_dyntopo_dab(SculptSession* ss, vec3 center, float radius, float detail, int refine, bool simplify_only);
// Detail Flood Fill: the whole mesh to the detail.
uint32_t sculpt_dyntopo_flood(SculptSession* ss, float detail, int refine);

// Multires (Blender's Multiresolution modifier / ZBrush's subdivision levels): the mesh holds the current level; the
// lower levels' positions and the higher levels' displacements (in the local frames of the level below) are kept in
// Mesh.sd->mr. Going down fits the lower level to the sculpted surface; going up adds the stored detail back.
typedef enum MultiresMode { MULTIRES_CATMULL_CLARK = 0, MULTIRES_SIMPLE, MULTIRES_LINEAR } MultiresMode;
int multires_levels(const Mesh* m);       // total levels (0: no multires)
int multires_level(const Mesh* m);        // the current one
bool multires_subdivide(Mesh* m, int mode, char* err, int err_cap); // adds a level above the top (goes to it)
bool multires_set_level(Mesh* m, int level, char* err, int err_cap);
bool multires_rebuild(Mesh* m, char* err, int err_cap); // Rebuild Subdivisions (unsubdivide: lower levels found)
bool multires_apply_base(Mesh* m);        // the base fits the current shape (Blender's Apply Base)
bool multires_delete_higher(Mesh* m);
bool multires_delete_lower(Mesh* m);
bool multires_apply(Mesh* m);             // keeps the current level as the mesh (no more levels)
void multires_free(struct Multires* mr);
struct Multires* multires_ref(struct Multires* mr);
bool multires_valid(const Mesh* m);       // the mesh still is the level the data says
// The base surface under the current level (the lower level subdivided), for the displacement brushes; NULL at
// level 0 or without multires. Cached until the level changes. verts: the current level's count.
const vec3* multires_base_surface(Mesh* m);
// Files: the levels' data as text lines (fileio.c) and back.
struct Multires;
void multires_write_text(const struct Multires* mr, void* file);
struct Multires* multires_read_text(const char* header, void* file, char* err, int err_cap); // header: the "mres" line

// ---------------------------------------------------------------------------------------------------------------
// Files: the settings and the mesh's sculpt data as lines of the .tlend (v34)
// ---------------------------------------------------------------------------------------------------------------
struct Scene;
SculptSettings* sculpt_settings_get(struct Scene* s); // the scene's, made with the defaults on first use
void sculpt_settings_write(const SculptSettings* s, void* file);
bool sculpt_settings_read_line(SculptSettings* s, const char* line); // one "sculptset"/"sbrush" line
void sculpt_data_write(const Mesh* m, void* file);
bool sculpt_data_read_line(Mesh* m, const char* line, void* file); // "smask" / "sfset" / "shide" / "sremesh" / "mres"

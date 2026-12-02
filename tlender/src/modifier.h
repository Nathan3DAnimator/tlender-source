// The modifier stack of each object (Blender's ob->modifiers): an ordered list in Scene.mods, POD like the object
// constraints (copied whole by the undo, remapped when objects are removed or duplicated). The Armature and Mesh
// Sequence Cache modifiers are items of the list that keep their settings where they always were (Object.deform_*,
// Object.cache_*); the Weighted Normal and Smooth by Angle stay on the mesh (Mesh.wn, auto smooth) and always act
// last. The evaluation (modifier_eval.c) writes the result into the mesh's deformed copy (Mesh.deformed), which
// object_eval_mesh hands to the viewport, the render, picking and the exporters.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "liquid_settings.h"
#include "granular_settings.h"
#include "math3d.h"
#include "cloth_settings.h"
#include "grass_settings.h"
#include "rigphys_settings.h"
#include "surface_fx_settings.h"
#include "voxel_fluid_settings.h"

struct Scene;
struct Object;
struct Mesh;

#define TL_MOD_NAME_LEN 64
#define TL_MOD_MAX_PER_OBJECT 64

// Shown in the viewport / in the render / in Edit Mode / on the cage, the panel open (Blender's eModifierMode and
// ui_expand_flag).
typedef enum ModifierFlag {
    MODF_VIEWPORT = 1, MODF_RENDER = 2, MODF_EDITMODE = 4, MODF_CAGE = 8, MODF_EXPANDED = 16, MODF_ACTIVE = 32
} ModifierFlag;

typedef struct MirrorSettings {
    uint8_t axis, bisect, flip; // bits X/Y/Z (Blender's use_axis, use_bisect_axis, use_bisect_flip_axis)
    bool clip;                  // Edit Mode: vertices can't cross the plane (Blender's use_clip)
    bool merge;                 // vertices closer to their mirror than merge_dist are merged
    bool vgroups;               // .L/.R vertex groups swap on the mirrored half
    bool mirror_u, mirror_v;    // the UVs flip on the mirrored half (around 0.5 + offset)
    float merge_dist, bisect_dist;
    float mirror_offset_u, mirror_offset_v; // the flip is around 0.5 + this / 2 (Blender's mirror_offset_u/v)
    float offset_u, offset_v;   // added to the mirrored UVs (offset_u/v)
    int object;                 // the mirror object (its origin and axes), -1: the object's own
} MirrorSettings;

typedef enum BevelLimit { BEVEL_LIMIT_NONE = 0, BEVEL_LIMIT_ANGLE, BEVEL_LIMIT_WEIGHT } BevelLimit;
#ifndef TL_BEVEL_OFFSET_TYPE // also in mesh_ops.h / modifier.h (the Bevel tool and modifier share it)
#define TL_BEVEL_OFFSET_TYPE
typedef enum BevelOffsetType { BEVEL_OFFSET = 0, BEVEL_WIDTH, BEVEL_DEPTH, BEVEL_PERCENT, BEVEL_ABSOLUTE } BevelOffsetType;
#endif
typedef struct BevelSettings {
    float width;                // Amount (m; percent with BEVEL_PERCENT)
    int segments;               // 1..100
    uint8_t limit;              // BevelLimit (Angle, as Blender 2.90+)
    uint8_t offset_type;        // BevelOffsetType
    float angle;                // radians (30 degrees)
    float profile;              // 0..1, 0.5 = circular
    bool clamp;                 // Clamp Overlap
    bool harden;                // Harden Normals (the new faces take the normals of the faces beside them)
    bool loop_slide, mark_seam, mark_sharp;
    int material;               // -1: the adjacent face's
    bool quad;                  // Quad Chamfer (3ds Max): only quads in the strips and corners (mesh_bevel's quad)
    float flat;                 // the segments toward the straight chord (0: on the profile; UI: Curvature = 1 - flat)
} BevelSettings;

typedef enum BooleanOp { BOOL_INTERSECT = 0, BOOL_UNION = 1, BOOL_DIFFERENCE = 2 } BooleanOp; // Blender's values
typedef enum BooleanSolver { BOOL_FAST = 0, BOOL_EXACT = 1 } BooleanSolver;
typedef struct BooleanSettings {
    uint8_t op;                 // BooleanOp (Difference)
    uint8_t solver;             // BooleanSolver (Exact)
    bool self_intersection, hole_tolerant;
    float double_threshold;     // Fast: overlap threshold (1e-6)
    int object;                 // the operand, -1: none (the modifier does nothing)
    // I27 Smart Bevel (Maya's / 3ds Max 2027's after a boolean): the edges where the result's faces from the object meet
    // the faces from the operand (the cut's seam) are beveled right after the cut. 0: off.
    float bevel_width;          // m (0)
    int bevel_segments;         // 3
    float bevel_profile;        // 0.5 (a circle)
    bool bevel_harden;          // Harden Normals on the new faces
} BooleanSettings;

typedef struct SolidifySettings {
    float thickness;            // 0.01
    float offset;               // -1..1 (-1: inward)
    bool even, quality_normals, rim, rim_only, flip;
    int material_offset, material_offset_rim;
} SolidifySettings;

// FIT_CURVE: the length is a curve object's (its path's length times its scale, as Blender's MOD_array)
typedef enum ArrayFit { ARRAY_FIT_COUNT = 0, ARRAY_FIT_LENGTH = 1, ARRAY_FIT_CURVE = 2 } ArrayFit;
typedef struct ArraySettings {
    uint8_t fit;                // ArrayFit
    int count;                  // 2
    float length;               // Fit Length
    bool use_relative, use_constant, use_object;
    vec3 relative;              // factors of the bounding box size (1, 0, 0)
    vec3 constant;              // meters
    int offset_object;          // its transform relative to the object, applied per copy
    bool merge, merge_first_last;
    float merge_dist;           // 0.01
    int start_cap, end_cap;     // objects whose meshes go at the ends, -1
    float offset_u, offset_v;
    int curve;                  // Fit Curve: the curve object, -1
} ArraySettings;

typedef enum SubsurfUvSmooth { SUBSURF_UV_NONE = 0, SUBSURF_UV_KEEP_CORNERS, SUBSURF_UV_KEEP_BOUNDARIES, SUBSURF_UV_ALL } SubsurfUvSmooth;
typedef enum SubsurfBoundary { SUBSURF_BOUNDARY_ALL = 0, SUBSURF_BOUNDARY_KEEP_CORNERS } SubsurfBoundary;
#define SUBSURF_MAX_LEVELS 11 // Blender's hard limit (the slider goes to 6)
typedef struct SubsurfSettings {
    int levels, render_levels;  // 1, 2
    int quality;                // 3 (kept for files; the limit positions here are exact)
    uint8_t uv_smooth;          // SubsurfUvSmooth (Keep Boundaries)
    uint8_t boundary;           // SubsurfBoundary
    bool creases;               // the edge creases sharpen
    bool limit_surface;         // vertices on the limit surface (Blender's default) or the level's control points
    bool simple;                // Simple subdivision (no smoothing)
} SubsurfSettings;

typedef enum WeldMode { WELD_ALL = 0, WELD_CONNECTED = 1 } WeldMode;
typedef struct WeldSettings {
    uint8_t mode;               // WeldMode
    float distance;             // 0.001
    bool loose_edges;           // Connected: loose edges collapse too
} WeldSettings;

typedef enum TriQuadMethod { TRI_QUAD_BEAUTY = 0, TRI_QUAD_FIXED, TRI_QUAD_ALTERNATE, TRI_QUAD_SHORTEST, TRI_QUAD_LONGEST } TriQuadMethod;
typedef enum TriNgonMethod { TRI_NGON_BEAUTY = 0, TRI_NGON_CLIP } TriNgonMethod;
typedef struct TriangulateSettings {
    uint8_t quad_method;        // TriQuadMethod (Shortest Diagonal, Blender 4.2+)
    uint8_t ngon_method;        // TriNgonMethod
    int min_vertices;           // 4: faces with fewer corners stay
} TriangulateSettings;

// Edge Split (mod_simple.c: mod_edge_split): the vertices split along the edges whose faces meet at more than the angle
// and the edges marked sharp (Blender's MOD_edgesplit.cc)
typedef struct EdgeSplitSettings {
    float angle;                // radians (30 degrees)
    bool use_angle;             // Edge Angle (on)
    bool use_sharp;             // Sharp Edges (on)
} EdgeSplitSettings;

typedef struct ScrewSettings {
    uint8_t axis;               // 0 X, 1 Y, 2 Z
    float angle;                // radians (2 pi)
    int steps, render_steps;    // 16
    float screw_offset;         // meters along the axis per iteration
    int iterations;             // 1
    bool merge, calc_normals, flip, smooth, object_offset;
    float merge_dist;           // 0.01
    int object;                 // the axis object, -1
} ScrewSettings;

typedef enum DisplaceDir { DISP_X = 0, DISP_Y, DISP_Z, DISP_NORMAL } DisplaceDir;
typedef struct DisplaceSettings {
    uint8_t direction;          // DisplaceDir (Normal)
    bool global;                // X/Y/Z in world space (Blender's space GLOBAL)
    float strength, mid_level;  // 1, 0.5: without a texture every vertex moves (1 - mid_level) * strength
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} DisplaceSettings;

// Mask (Blender's): only the vertices of a vertex group stay (or of the groups of the armature's selected bones), the
// faces whose corners all stay and the edges whose ends stay.
typedef enum MaskMode { MASK_VGROUP = 0, MASK_ARMATURE = 1 } MaskMode;
typedef struct MaskSettings {
    uint8_t mode;               // MaskMode
    char vgroup[TL_MOD_NAME_LEN];
    int armature;               // MASK_ARMATURE: the armature object, -1
    float threshold;            // a vertex stays when its weight is above it (0)
    bool invert;
} MaskSettings;

// Surface Deform (Blender's): the mesh follows a target surface. Bound (the Bind button), each vertex keeps its place
// relative to the target's nearest faces as they were without the target's deformation (Armature, Cache, simulations),
// and follows them as they move; Falloff sharpens the blend of the faces, Strength mixes with the input.
typedef struct SurfaceDeformSettings {
    int target;                 // -1: does nothing
    float falloff;              // 4
    float strength;             // 1
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
    bool bound;                 // Bind: off, the modifier does nothing (as Blender's unbound one)
} SurfaceDeformSettings;

// Mesh Deform (Blender's): a closed cage mesh deforms the mesh inside it. Bound, every vertex keeps weights of the cage's
// vertices (mean value coordinates over the cage's triangles, Blender's are harmonic over a voxel grid) as the cage was
// without its deformation, and moves by their motion.
typedef struct MeshDeformSettings {
    int object;                 // the cage, -1
    int precision;              // 5 (Blender's grid size; kept for the file)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
    bool dynamic;               // Blender's Dynamic (kept for the file)
    bool bound;
} MeshDeformSettings;

// Decimate (Blender's; mod_decimate.c): fewer faces. Collapse: edges collapsed until ratio * the triangle count is
// left; Un-Subdivide: every other vertex of a quad grid taken away, `iterations` times (two undo one subdivision);
// Planar: faces and edges under the angle limit dissolved.
typedef enum DecimateMode { DECIM_COLLAPSE = 0, DECIM_UNSUBDIV = 1, DECIM_DISSOLVE = 2 } DecimateMode; // Blender's values
typedef struct DecimateSettings {
    uint8_t mode;               // DecimateMode
    float ratio;                // Collapse: 1 (nothing)
    int iterations;             // Un-Subdivide: 0
    float angle_limit;          // Planar: radians (5 degrees)
    bool triangulate;           // Collapse: the quads left whole become triangles too
    bool dissolve_boundaries;   // Planar: All Boundaries
} DecimateSettings;

// Remesh (Blender's; mod_remesh.c): a new quad mesh over the volume. Voxel at voxel_size; Blocks / Smooth on a grid of
// 2^octree_depth cells over the largest side / scale. Sharp is evaluated as Smooth.
typedef enum RemeshMode { REMESH_BLOCKS = 0, REMESH_SMOOTH = 1, REMESH_SHARP = 2, REMESH_VOXEL = 3 } RemeshMode; // Blender's values
typedef struct RemeshSettings {
    uint8_t mode;               // RemeshMode (Voxel)
    int octree_depth;           // 4
    float scale;                // 0.9
    float voxel_size;           // 0.1
    float threshold;            // Remove Disconnected: pieces under this share of the largest go (1)
    bool remove_disconnected;   // on
    bool smooth_shade;
} RemeshSettings;

// Shrinkwrap (Blender's; mod_wrap.c): the vertices onto the target's surface.
typedef enum ShrinkMethod { SHRINK_NEAREST_SURFACE = 0, SHRINK_PROJECT = 1, SHRINK_NEAREST_VERTEX = 2 } ShrinkMethod; // Blender's values
typedef enum ShrinkMode {
    SHRINK_MODE_ON_SURFACE = 0, SHRINK_MODE_INSIDE, SHRINK_MODE_OUTSIDE, SHRINK_MODE_OUTSIDE_SURFACE, SHRINK_MODE_ABOVE_SURFACE
} ShrinkMode;
typedef enum ShrinkCull { SHRINK_CULL_OFF = 0, SHRINK_CULL_FRONT = 1, SHRINK_CULL_BACK = 2 } ShrinkCull;
typedef struct ShrinkwrapSettings {
    int target;                 // -1: does nothing
    uint8_t method;             // ShrinkMethod
    uint8_t mode;               // ShrinkMode (how the offset is kept)
    uint8_t cull;               // Project: ShrinkCull
    uint8_t project_axis;       // Project: bits 1 X, 2 Y, 4 Z of the object's axes; 0: along the vertex normals
    bool positive, negative;    // Project: the directions tried (positive on)
    float offset;               // distance kept from the target
    float project_limit;        // Project: 0 no limit
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} ShrinkwrapSettings;

// Lattice (Blender's; mod_wrap.c): the vertices follow the control points of a Lattice object (lattice_object.h).
typedef enum LatticeInterp { LATTICE_LINEAR = 0, LATTICE_CARDINAL = 1, LATTICE_BSPLINE = 2 } LatticeInterp; // Blender's KEY_* values
typedef struct LatticeSettings {
    int object;                 // -1: does nothing
    float strength;             // 1
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} LatticeSettings;

// --- Studio deformers (plan item I21) ---
// Nonlinear (mod_nonlinear.c): six deformations along an axis of a handle (another object's frame, or the object's own
// axes), limited by the Low and High bounds along it. With the defaults nothing moves.
typedef enum NonlinearMode { NONLIN_BEND = 0, NONLIN_TWIST, NONLIN_FLARE, NONLIN_SQUASH, NONLIN_SINE, NONLIN_WAVE } NonlinearMode;
typedef struct NonlinearSettings {
    uint8_t mode;               // NonlinearMode
    uint8_t axis;               // 0 X, 1 Y, 2 Z of the handle (Z)
    int object;                 // the handle, -1: the object's own axes
    float low, high;            // the bounds along the axis (-1, 1); Wave: the smallest and largest radius
    float envelope;             // 1: how much of the deformation is applied
    float curvature;            // Bend: the angle between the two bounds, radians
    float start_angle, end_angle; // Twist: radians at the low and the high bound
    float start_flare_b, start_flare_c, end_flare_b, end_flare_c; // Flare: the cross-section's scale at each bound (1)
    float curve;                // Flare: a bulge (> 0) or a waist (< 0) between the bounds
    float factor;               // Squash: > 0 stretches, < 0 squashes
    float expand;               // Squash: how much the cross-section answers (1: keeps the volume at the peak)
    float max_expand_pos;       // Squash: where between the bounds the cross-section changes most (0.5)
    float amplitude, wavelength, offset, dropoff; // Sine, Wave (0, 2, 0, 0)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} NonlinearSettings;

// How a deformer's strength falls from 1 at the center to 0 at its radius (mod_deform.h: dfm_falloff).
typedef enum DeformFalloff { DFALL_SMOOTH = 0, DFALL_LINEAR, DFALL_SPHERE, DFALL_ROOT, DFALL_SHARP, DFALL_CONSTANT } DeformFalloff;

// Cluster (mod_cluster.c): the vertices take the motion of a handle object since it was bound, times their weight.
typedef struct ClusterSettings {
    int object;                 // the handle, -1: does nothing
    float envelope;             // 1
    bool bound;                 // bind holds the rest (deformer_ops.h: deformer_bind_handle)
    mat4 bind;                  // the handle's frame in the object's space when it was bound
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} ClusterSettings;

// Soft Mod (mod_cluster.c): the same motion, fading with the distance to a center.
typedef struct SoftModSettings {
    int object;                 // the handle, -1
    float envelope;             // 1
    bool bound;
    mat4 bind;
    vec3 center;                // the falloff center, in the object's space (the handle's origin at the bind)
    float radius;               // the falloff radius (1)
    uint8_t falloff;            // DeformFalloff (Smooth)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} SoftModSettings;

// Delta Mush (mod_deltamush.c): what the stages before it did is smoothed and the detail of the object's mesh at rest
// is put back on top. The mesh must reach it with the vertices of the object's mesh (no stage before it that makes
// vertices).
typedef struct DeltaMushSettings {
    int iterations;             // smoothing passes (10)
    float smooth;               // how far each pass moves a vertex towards its neighbors' average, 0..1 (0.5)
    float displacement;         // how much of the detail comes back (1; 0: the smoothed mesh)
    float envelope;             // 1
    bool pin_border;            // the vertices of open borders are not smoothed (on)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} DeltaMushSettings;

// Wire (mod_wire.c): a curve object pulls the mesh near it. The base wire is another curve object with the same
// splines and points: the wire's shape at rest (deformer_ops.h: deformer_wire_base_add copies the wire into one).
typedef struct WireSettings {
    int object;                 // the wire (a curve object), -1
    int base;                   // the base wire (a curve object), -1: does nothing
    float dropoff;              // the distance from the base wire where the pull ends (1)
    float envelope;             // 1
    float scale;                // the offset from the curve is scaled by it (1)
    float rotation;             // how much of the curve's turning the offset takes, 0..1 (1)
    uint8_t falloff;            // DeformFalloff (Smooth)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} WireSettings;

// Spline Wrap (mod_splinewrap.c, I28): one axis of the object is laid along a curve object (its first spline).
typedef struct SplineWrapSettings {
    int object;                 // the curve object, -1: does nothing
    uint8_t axis;               // the object's axis that follows the curve: 0 X, 1 Y, 2 Z
    bool keep_length;           // the object keeps its length along the curve (else it is stretched over from..to)
    float offset;               // slides the object along the curve, in curve lengths (0)
    float from, to;             // the part of the curve the object covers, 0..1 (0, 1)
    float envelope;             // 1
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} SplineWrapSettings;

// Proximity Wrap (mod_proxwrap.c): the mesh follows a driver mesh by nearness to its surface at rest.
typedef enum ProxWrapMode { PWRAP_OFFSET = 0, PWRAP_SNAP, PWRAP_RIGID } ProxWrapMode;
typedef struct ProxWrapSettings {
    int target;                 // the driver (a mesh object), -1
    uint8_t mode;               // ProxWrapMode
    float falloff;              // the rest distance to the driver where the pull ends (0: no limit)
    uint8_t falloff_curve;      // DeformFalloff
    int smooth;                 // smoothing passes of the motion (0)
    float envelope;             // 1
    bool bound;                 // bind holds where the driver was (deformer_ops.h: deformer_bind_target)
    mat4 bind;                  // the driver's frame in the object's space when it was bound
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} ProxWrapSettings;

// Geometry Nodes (Blender's "NODES" modifier, plan item M2a): evaluates a node group of the scene (geonodes.h) on the
// mesh that reaches it.
typedef struct GeoNodesSettings {
    char group[TL_MOD_NAME_LEN]; // the node group's name (Scene.geo_groups), "": none (the mesh passes through)
    int bake;                    // M2b: the baked geometry's id (geonodes.h geobake_*), 0: not baked (the group is evaluated)
} GeoNodesSettings;

// Tension (mod_tension.c, plan item I44, the idea of Maya's dgaTension): per vertex, how much its edges are shorter
// (squash) or longer (stretch) than in the object's mesh at rest, written as point attributes for the materials:
// "tension" (squash positive, stretch negative), "tension_squash" and "tension_stretch" (0..1). The mesh must reach it
// with the object's own vertices (deformers before it, no stage that makes vertices).
typedef struct TensionSettings {
    float strength;             // the relative change is multiplied by it (1)
    int smooth;                 // smoothing passes over the neighbors (0)
    char vgroup[TL_MOD_NAME_LEN];
    bool invert_vgroup;
} TensionSettings;

typedef struct Modifier {
    int object;                 // the owner
    int type;                   // ModifierType (modifier_types.h)
    char name[TL_MOD_NAME_LEN];
    uint32_t flags;             // ModifierFlag
    // I26 (3ds Max's stack with a selection): the stage acts only on this vertex group's vertices, by their weight
    // ("": all of them). The deformers blend their result with their input per vertex; the Bevel bevels only the edges
    // whose two ends are in the group (modifier_type_selectable).
    char sel_group[TL_MOD_NAME_LEN];
    bool sel_invert;
    // I26 (3ds Max's instanced modifier): the items with the same nonzero id share their settings (the union below; the
    // name, the toggles and the selection stay each one's). inst_hash: the settings' hash when the group was last made
    // equal (mods_sync_instances finds the one that changed by it).
    uint32_t instance;
    uint64_t inst_hash;
    union {
        MirrorSettings mirror;
        BevelSettings bevel;
        BooleanSettings boolean;
        SolidifySettings solidify;
        ArraySettings array;
        SubsurfSettings subsurf;
        WeldSettings weld;
        TriangulateSettings tri;
        EdgeSplitSettings esplit;
        ScrewSettings screw;
        DisplaceSettings displace;
        MaskSettings mask;
        SurfaceDeformSettings sdef;
        MeshDeformSettings mdef;
        DecimateSettings decimate;
        RemeshSettings remesh;
        ShrinkwrapSettings shrinkwrap;
        LatticeSettings lattice;
        NonlinearSettings nonlinear;
        ClusterSettings cluster;
        SoftModSettings softmod;
        DeltaMushSettings deltamush;
        WireSettings wire;
        ProxWrapSettings proxwrap;
        SplineWrapSettings splinewrap;
        GeoNodesSettings nodes;     // MOD_GEOMETRY_NODES (geonodes.h)
        TensionSettings tension;    // MOD_TENSION (I44)
        struct {
            uint32_t uid; // the ParticleSystem (particles.h) this item stands for
        } psys;
        LiquidSettings liquid; // MOD_LIQUID (liquid_settings.h: domain, flow or effector)
        GranularSettings granular; // MOD_GRANULAR_TERRAIN (granular_settings.h)
        ClothSettings cloth;        // MOD_CLOTH (cloth_settings.h)
        SoftBodySettings softbody;  // MOD_SOFTBODY
        RopeSettings rope;          // MOD_ROPE
        GrassSettings grass;        // MOD_GRASS (grass_settings.h)
        TissueSettings tissue;      // MOD_TISSUE (rigphys_settings.h: Muscles & Fat)
        BurnSettings burn;          // MOD_BURN (surface_fx_settings.h, burn.h)
        WetLayerSettings wet;       // MOD_WET_LAYER
        VoxelFluidSettings voxel;   // MOD_VOXEL_FLUID (voxel_fluid_settings.h: domain, source or obstacle)
    };
} Modifier;

typedef struct ModStack {
    Modifier* items;            // grouped by object in stack order (the order inside an object is the stack's)
    int count, cap;
    uint32_t revision;          // bumped by every change through these functions (the evaluation compares it)
} ModStack;

void modstack_free(ModStack* m);
bool modstack_copy(ModStack* dst, const ModStack* src); // false without memory (dst empty)

// Blender's defaults of a type (name, flags, settings) into md (object -1).
void modifier_defaults(Modifier* md, int type);
// Indices into s->mods.items of an object's modifiers, in stack order; returns the count (at most cap).
int mods_of_object(const struct Scene* s, int object, int* out, int cap);
int mods_count_of(const struct Scene* s, int object);
// The object's first modifier of a type, or -1 (an index into s->mods.items).
int mods_find(const struct Scene* s, int object, int type);
// Adds a modifier of a type with the defaults at the end of the object's stack (name made unique on the object, as
// Blender's "Mirror.001"); returns its index or -1. The Armature / Mesh Sequence Cache ones also set the object's
// fields. The new one becomes the active one.
int mods_add(struct Scene* s, int object, int type);
void mods_remove(struct Scene* s, int index);
// Moves up (-1) or down (+1) inside the object's stack, or to the first / last place; false when it can't.
bool mods_move(struct Scene* s, int index, int delta);
bool mods_move_to(struct Scene* s, int index, bool first);
int mods_duplicate(struct Scene* s, int index); // the copy right after it, -1
// Applies the modifier (Blender's Ctrl+A): the stack up to it evaluated into the object's mesh, which the object then
// owns alone (a shared mesh is copied first), and the modifier removed. Only the first one of the stack can be applied
// without a warning in Blender; here any can (the ones before it apply too, like Blender's "Apply" on a later one would
// need). Returns false with a reason in err (translated) when it can't (no memory, nothing to apply).
bool mods_apply(struct Scene* s, int index, char* err, int err_cap);
// Applies every modifier of the object (the evaluated mesh becomes its mesh) except the Armature ones when keep_armature.
bool mods_apply_all(struct Scene* s, int object, bool keep_armature, char* err, int err_cap);
// Maya's Delete History (plan item MI23): the object's modifiers go into its mesh, from the top of the stack down.
// keep_deformers (Delete Non-Deformer History): the Armature and the modifiers that only move vertices stay, with
// what is below them in the stack still below. Physics modifiers always stay (nothing of the mesh to apply), disabled
// ones are dropped. Returns how many modifiers left the stack.
int mods_delete_history(struct Scene* s, int object, bool keep_deformers, char* err, int err_cap);
void mods_set_active(struct Scene* s, int index);
int mods_active(const struct Scene* s, int object);
void mods_rename(struct Scene* s, int index, const char* name);
void mods_touch(struct Scene* s); // a change made directly on the settings (also makes the instances equal)

// I26: instanced modifiers (3ds Max). mods_instance_to: a copy of the modifier on each of the objects, sharing its
// settings with it (an object that can't have it is skipped); returns how many were made. mods_make_unique: the item
// leaves its group (its settings stay as they are). mods_instance_users: the items of the group (1 when not instanced).
// mods_sync_instances: the item of each group whose settings changed since the last call is copied to the others (two
// changed at once: the first in the stack wins); returns how many items were changed.
int mods_instance_to(struct Scene* s, int index, const int* objects, int n);
void mods_make_unique(struct Scene* s, int index);
int mods_instance_users(const struct Scene* s, int index);
int mods_sync_instances(struct Scene* s);
// I26: the stage's weight of each vertex of `in` (sel_group, inverted when sel_invert) into w (in->vert_count); false
// when the modifier has no selection or the mesh doesn't have the group (then the stage acts on every vertex... or, with
// a group that doesn't exist, on none: *none is set).
// I26: the object's selected vertices (Edit Mode's selection, kept in the mesh) become the modifier's selection: its
// group (made "<modifier name> Sel" when it has none) gets weight 1 on them and loses the others. Returns how many
// vertices it holds, -1 when it can't (no mesh, a type that can't be limited, no memory).
int mods_sel_from_mesh(struct Scene* s, int index);
bool modifier_sel_weights(const Modifier* md, const struct Mesh* in, float* w, bool* none);

// Upkeep (scene.c and the file readers call them).
void mods_objects_removed(struct Scene* s, const int* remap, int old_count);
void mods_objects_duplicated(struct Scene* s, const int* copy_of, int count);
// Old files and code that set Object.deform_modifier / cache_modifier: the stack gets (or loses) their items.
void mods_sync(struct Scene* s);
// The objects a modifier reads (cutter, mirror object, offset object, caps, screw axis); returns the count (<= 4).
int modifier_refs(const Modifier* md, int* out);
// The object is a modifier's operand (a cutter or a mirror object of another object).
bool mods_object_is_operand(const struct Scene* s, int object);

// The object has a modifier that makes geometry (not only the Armature / Cache): its evaluation takes the general path.
bool mods_object_generates(const struct Scene* s, int object, bool editmode);
// Every object index of a modifier (owner and references) moved by base (appending a scene).
void mods_shift_objects(Modifier* md, int base);
// The stack's item with md's owner and name (hint first), -1.
int mods_find_same(const struct Scene* s, const Modifier* md, int hint);

// Settings by Blender's RNA names ("use_axis=1,0,0", "merge_threshold=0.001", "mirror_object=3"): the .tlend lines and
// the tests use them (modifier_params.c). Object references are object indices (-1 none). modifier_set_param returns
// false for an unknown name or a bad value; modifier_params writes every setting of the type ("k=v;k=v") and returns
// the length.
bool modifier_set_param(Modifier* md, const char* name, const char* value);
bool modifier_set_params(Modifier* md, const char* list); // "k=v;k=v" (unknown names are skipped: newer files)
int modifier_params(const Modifier* md, char* out, int cap);
// Appends a modifier as it is (file readers: the owner's items come in stack order); false without memory.
bool mods_append_loaded(struct Scene* s, const Modifier* md);

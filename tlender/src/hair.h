// Hair (Blender's Curves object with its hair node groups, XGen style): guide curves attached to a surface mesh, and
// the strands made from them by a stack of hair modifiers (interpolation, length, clump, frizz, curl, noise, braid,
// trim), or instances of objects scattered on the surface (Blender's Distribute Points on Faces + Instance on Points).
//
// - Guides: polylines in the surface object's space at rest, each attached to a triangle of the surface (index, the
//   barycentric coordinates and its UV, so it can be found again when the topology changes). They follow the
//   surface's deformation (armature, shape keys) through the rotation of their triangle (Blender's Deform Curves on
//   Surface).
// - Children ("fios", millions): roots spread on the surface (random or Poisson disk, density masked by a vertex
//   group or an image), each with up to HAIR_GUIDE_K guides weighted by distance. Their table (HairChild, 64 bytes)
//   is made on the CPU when the distribution changes; the points are made from it on the GPU (hair_gpu.h, the same
//   math as hair_gen.h) or on the CPU (render, export, tests).
// - Dynamics (hair_dynamics.h): a solver per guide, pluggable; the children follow the simulated guides.
#pragma once
struct Scene; // before the prototypes: a struct first named inside one would be another type (clang)
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "mesh.h"

#define TL_HAIR_NAME_LEN 64
#define TL_HAIR_PATH_LEN 260
#define HAIR_MAX_MODS 16
#define HAIR_MAX_INSTANCE_OBJECTS 16
#define HAIR_GUIDE_K 4          // guides interpolated per child (Blender's Interpolate Curves: Max Neighbors 4)
#define HAIR_GUIDE_SAMPLES 16   // guides resampled by arc length for the interpolation
#define HAIR_MOD_PARAMS 6
#define HAIR_MAX_SEGMENTS 64

typedef enum HairKind { HAIR_STRANDS = 0, HAIR_INSTANCES = 1 } HairKind;
// How an instance picks its object: at random, every one as likely, or at random by the objects' weights
typedef enum HairInstPick { HAIR_PICK_RANDOM = 0, HAIR_PICK_WEIGHTED = 1 } HairInstPick;
// How many roots: a total count, or a density (per square meter of the surface at rest).
typedef enum HairDistMode { HAIR_DIST_COUNT = 0, HAIR_DIST_DENSITY = 1 } HairDistMode;
// The strands' material: the hair object's (its slot 1, or a diffuse of its color), the material of the surface face where each
// root is (the surface object's slot of that face), or the hair's own material colored by the surface at the root (each
// shader's unlinked color input reads the surface material's color at the root's UV, image textures included).
typedef enum HairMaterialMode { HAIR_MAT_OWN = 0, HAIR_MAT_SURFACE = 1, HAIR_MAT_SURFACE_COLOR = 2, HAIR_MAT_COUNT } HairMaterialMode;

// The hair modifiers (the stack applies them in order to every strand, after the interpolation). Their parameters
// (p[]) by type, as in the UI:
//   LENGTH: p0 factor (1), p1 random shortening 0..1 (0)
//   CLUMP:  p0 factor 0..1 (0.5), p1 shape: exponent of the profile along the strand (1), p2 tip spread 0..1 (0)
//   FRIZZ:  p0 amount m (0.01), p1 frequency (turns along the strand, 8), p2 shape: exponent (1)
//   CURL:   p0 radius m (0.01), p1 frequency (turns along the strand, 5), p2 start 0..1 (0.1), p3 random phase 0/1 (1)
//   NOISE:  p0 amount m (0.02), p1 scale (10, per meter), p2 shape exponent (1)
//   BRAID:  p0 radius m (0.02), p1 frequency (crossings along the strand, 6), p2 strands (3)
//   TRIM:   p0 random cut 0..1 (0.3), p1 minimum length kept 0..1 (0.2)
typedef enum HairModType {
    HMOD_LENGTH = 0, HMOD_CLUMP, HMOD_FRIZZ, HMOD_CURL, HMOD_NOISE, HMOD_BRAID, HMOD_TRIM, HMOD_COUNT
} HairModType;

typedef struct HairMod {
    uint8_t type;      // HairModType
    bool show_viewport, show_render;
    char name[TL_HAIR_NAME_LEN];
    float p[HAIR_MOD_PARAMS];
} HairMod;

// Guide curves (Blender's CurvesGeometry): points of curve c are pts[start[c] .. start[c + 1]).
typedef struct HairGuides {
    uint32_t count, cap;
    uint32_t* start;    // count + 1
    vec3* pts;          // surface object space, at rest; pts[start[c]] is the root
    uint32_t pt_count, pt_cap;
    uint32_t* tri;      // per curve: the surface triangle of its root (Mesh.rindices / 3), UINT32_MAX: not attached
    float (*bary)[2];   // per curve: barycentric coordinates of the root in it (weights of corners 1 and 2)
    float (*uv)[2];     // per curve: the root's UV (to attach again after a topology change)
    float* sel;         // per curve: selection 0..1 (the sculpt brushes' mask, Blender's .selection)
} HairGuides;

// Dynamics settings (hair_dynamics.h): the solver by name and the parameters every solver reads.
typedef struct HairDynamics {
    bool on;
    char solver[32];     // "spring" (hair_dynamics.c); others register themselves
    float stiffness;     // pull back to the rest shape 0..1 (0.2)
    float damping;       // 0..1 (0.05)
    float gravity;       // multiplier of the scene's -9.81 m/s^2 (1)
    int iterations;      // length constraint passes (4)
    int substeps;        // per frame (2)
    // The "strand" solver (world space, hair_dynamics.c); appended in v41
    float bend;          // keeps each segment's angle to the one before it 0..1 (0.5)
    float inertia;       // 0..1: how much the hair lags behind its object's own motion (1; 0 rides along rigidly)
    float stretch;       // the most a segment may stretch, fraction of its rest length (0.02)
    bool collide_surface; // the strands stay out of their own surface (true)
    float collide_distance; // how far out of it (m, 0.002; at least the root radius)
    // The "realistic" solver (hair_physics.c, on the GPU); appended in v59
    float tip_stiffness; // the shape stiffness at the tip, a fraction of the root's (0.3)
    float friction;      // hair-hair friction 0..1 (0.2): the velocities pulled toward their neighbors'
    float volume;        // volume preservation 0..1 (0.3): dense places push the strands apart
    float surface_friction; // friction on the surface and the colliders 0..1 (0.3)
    float air;           // air drag per second 0..1 (0.1)
    bool gpu;            // simulate on the GPU when there is one (true)
    bool bake_disk;      // the bake goes to files (one per frame) next to the scene file, or to bake_dir
    char bake_dir[TL_HAIR_PATH_LEN]; // the disk bake's folder ("" : <file>_hair/<object>)
    bool baked;          // the frames are baked: the simulation plays them back and its settings are locked
} HairDynamics;

typedef struct Hair {
    bool used;
    int refcount;
    char surface[TL_HAIR_NAME_LEN]; // the surface object (by name, like the curves' bevel objects)
    uint8_t kind;        // HairKind
    HairGuides guides;
    // Distribution of the children / instances
    uint8_t dist_mode;   // HairDistMode
    int count;           // HAIR_DIST_COUNT (1000)
    float density;       // HAIR_DIST_DENSITY: per m^2 (1000)
    float min_dist;      // Poisson disk: roots at least this far apart (0: random)
    int seed;
    char density_group[TL_HAIR_NAME_LEN];  // vertex group of the surface masking the density ("" none)
    char density_image[TL_HAIR_PATH_LEN];  // image read at the surface's UVs (red channel; "" none)
    bool density_invert;
    // Strands
    float radius_root, radius_tip; // m (Blender's Set Hair Curve Profile: 0.005 to 0)
    int segments_view;   // points - 1 of every strand in the viewport (8)
    int segments_render; // and in the render (12)
    float display_fraction; // the share of the children drawn in the viewport (Blender's Viewport Display Percentage)
    bool show_guides;    // the guides over the strands (always in Sculpt Mode)
    bool children;       // off: only the guides are the hair (Blender without Interpolate Hair Curves)
    bool lod;            // fewer segments when the hair is small on screen
    float color[3];      // viewport color (the material's Base Color wins in the render)
    uint8_t mat_mode;    // HairMaterialMode: the strands' material (own, the surface face's, own colored by the surface)
    HairMod mods[HAIR_MAX_MODS];
    int mod_count, mod_active;
    // Instances (HAIR_INSTANCES)
    char inst_objects[HAIR_MAX_INSTANCE_OBJECTS][TL_HAIR_NAME_LEN];
    int inst_count;      // objects in inst_objects
    float inst_scale, inst_scale_random; // scale and its random reduction 0..1
    float inst_rot_random; // random tilt (radians)
    bool inst_align;     // the instance's Z follows the surface normal (else the object's +Z)
    bool inst_spin;      // random spin around Z
    // Instances from a collection (collection.h; "" none): inst_objects is filled from its objects with a mesh, in its
    // order (scene_colls_update). The pick: every object as likely, or by inst_weight (per slot of inst_objects).
    char inst_collection[TL_HAIR_NAME_LEN];
    uint8_t inst_pick;   // HairInstPick
    float inst_weight[HAIR_MAX_INSTANCE_OBJECTS]; // 1
    HairDynamics dyn;
    // A legacy hair particle system of a .blend (hair_psys.h), NULL: none. While its parents are the guides (same count)
    // the strands are Blender's: its children and modifiers instead of the Tlender children and hair modifiers.
    struct HairPsys* psys;
    // A Curves object's hair node group of a .blend (hair_bnodes.h: Interpolate / Generate Hair Curves), NULL: none.
    // Like psys, while its guides are the ones it was made with the strands are Blender's.
    struct HairBNodes* bnodes;
    uint32_t revision;   // bumped on every change of the guides or settings (hair_changed)
    uint32_t guide_revision; // bumped when only the guides' shapes moved (sculpt, dynamics)
    struct HairRuntime* rt; // runtime caches (children table, resampled guides, simulation), never copied or saved
    uint32_t gpu_uid;    // runtime: its state in the viewport (hair_gpu.c), 0: none yet; never copied
    uint32_t gpu_uid_rt; // runtime: its state in the Real-Time engine (hair_gpu.c, a device of its own), 0: none yet; never copied
} Hair;

// One child: 16 uints, also the GPU's record (hair.comp):
//  v[3]    surface vertices of its root triangle
//  bary    unorm16 x 2: the weights of v[1] and v[2]
//  nrm     snorm16 x 2: its rest normal (octahedral)
//  frame   snorm16 x 4: quaternion of its triangle's rest frame (the deformation's reference)
//  guide[] HAIR_GUIDE_K guides (UINT32_MAX: none)
//  w       unorm16 x 4: their weights (sum 1)
//  seed    random number of the child
//  obj     instances: the object (index into Hair.inst_objects)
//  tri     the root triangle (CPU only: the material modes)
typedef struct HairChild {
    uint32_t v[3];
    uint32_t bary;
    uint32_t nrm;
    uint32_t frame[2];
    uint32_t guide[HAIR_GUIDE_K];
    uint32_t w[2];
    uint32_t seed;
    uint32_t obj;
    uint32_t tri;   // the root triangle (rest Mesh.rindices / 3; the GPU doesn't read it)
} HairChild;

// The table made from the distribution. Children are in a random order (any prefix is an even sample: the display
// fraction draws the first ones); instances are grouped by object (obj_start[k] .. obj_start[k + 1]), each group in
// a random order.
typedef struct HairChildren {
    HairChild* c;
    uint32_t count;
    uint32_t obj_start[HAIR_MAX_INSTANCE_OBJECTS + 1];
    uint64_t key;        // what it was made from
    double build_ms;
    double wanted;       // the roots the density asked for when the ceiling cut them (hair_density_ceiling); 0: no cut
} HairChildren;

// From how many roots a density is checked against the surface (and the panel warns), and the absolute ceiling.
#define HAIR_ROOTS_WARN 2000000.0
#define HAIR_ROOTS_MAX 50e6
// The most roots a density may make on a surface: HAIR_ROOTS_MAX, and above HAIR_ROOTS_WARN no more than 16 times what
// the density gives on the surface's typical triangles (triangle count x median area). A mesh with a vertex thrown far
// away (a damaged file: one spike of thousands of square meters on a 12 m2 sphere) asked for 50 million roots, 13 s
// and a render out of memory; a mesh of even triangles is never cut. area: every triangle's (tri_count of them).
double hair_density_ceiling(const float* area, uint32_t tri_count, double density);

// Guides resampled for the interpolation (by arc length, HAIR_GUIDE_SAMPLES points relative to the root, in the
// surface's rest space) with the rest root and normal: HAIR_GUIDE_STRIDE floats per guide, also the GPU's layout.
#define HAIR_GUIDE_STRIDE (8 + 3 * HAIR_GUIDE_SAMPLES) // root xyz, length, normal xyz, pad, samples
typedef struct HairGuideTable {
    float* f;            // HAIR_GUIDE_STRIDE * count
    uint32_t count;
    uint32_t serial;     // bumped when the shapes change (the GPU uploads again)
} HairGuideTable;

// The strands are Blender's (a .blend particle system or hair node group, hair_psys.h / hair_bnodes.h), made on the CPU;
// with the guides alone too: no children table.
bool hair_psys_active(const Hair* h);
static inline bool hair_cpu_strands(const Hair* h) { return !h->children || hair_psys_active(h); }

// --- Data ---
void hair_reset(Hair* h);           // an empty, used hair with Blender's defaults
void hair_free(Hair* h);            // also the runtime
bool hair_copy(Hair* dst, const Hair* src); // dst empty or freed; false without memory
void hair_changed(Hair* h);         // settings or guides changed: the children are made again
void hair_shapes_changed(Hair* h);  // only guide shapes moved (same count and roots): the interpolation follows
const char* hair_mod_type_name(int type); // msgid
void hair_mod_defaults(HairMod* m, int type);
HairMod* hair_add_mod(Hair* h, int type);  // appended with its defaults and a unique name; NULL when full
void hair_remove_mod(Hair* h, int index);
void hair_move_mod(Hair* h, int index, int dir); // -1 up, +1 down

// --- Guides ---
void guides_clear(HairGuides* g);
bool guides_reserve(HairGuides* g, uint32_t curves, uint32_t points);
// Appends a curve of n points (root first) attached at (tri, bary, uv); returns its index or -1 without memory.
int guides_add(HairGuides* g, const vec3* pts, uint32_t n, uint32_t tri, const float bary[2], const float uv[2]);
// Removes the curves whose keep[c] is false (order kept).
void guides_remove(HairGuides* g, const bool* keep);
// Changes the point count of curve c to n (the shape resampled by arc length, root kept).
bool guides_resample(HairGuides* g, uint32_t c, uint32_t n);
float guides_length(const HairGuides* g, uint32_t c);

// --- The surface ---
// A surface mesh read for hair: its triangles (vertex indices), their rest frames, the corner normals and UVs.
typedef struct HairSurface {
    const Mesh* m;
    uint32_t tri_count;
    const uint32_t* rindices; // m->rindices (loops of each triangle's corners)
} HairSurface;
// Position, normal (smooth corner normals interpolated) and UV of a point of triangle t at rest.
vec3 hair_surface_point(const Mesh* m, uint32_t t, const float bary[2], vec3* nrm, float uv[2]);
// The frame of a triangle from its three positions: x along its first edge, z its normal (Blender's deformation of
// curves on a surface rotates the guides by the change of this frame).
void hair_tri_frame(vec3 p0, vec3 p1, vec3 p2, vec3 axes[3]);
// The closest point of the mesh to p: its triangle and barycentric coordinates (in threads for large meshes when
// called with many points: hair_attach_points). False on an empty mesh or a non-finite p (*tri then untouched).
bool hair_closest_on_mesh(const Mesh* m, vec3 p, uint32_t* tri, float bary[2]);
// Attaches every guide again: by its UV where the mesh has UVs, else by the closest point to its root.
void hair_reattach(Hair* h, const Mesh* surface);
// The surface mesh object of a hair object (by name), -1.
int hair_surface_object(const struct Scene* s, const Hair* h);

// --- Children ---
// The table for the surface at rest (m) and the guides (in threads). False without memory.
bool hair_children_build(const Hair* h, const Mesh* m, HairChildren* out);
void hair_children_free(HairChildren* c);
// The resampled guides (rest roots and normals from m), in the guides' order.
bool hair_guide_table_build(const Hair* h, const Mesh* m, HairGuideTable* out);
void hair_guide_table_free(HairGuideTable* t);
// The runtime of a hair, brought up to date for its surface at rest (children and guide table); NULL without one.
struct HairRuntime* hair_runtime(Hair* h, const Mesh* surface_rest);
const HairChildren* hair_runtime_children(const struct HairRuntime* rt);
const HairGuideTable* hair_runtime_guides(const struct HairRuntime* rt);
// The simulation slot of the runtime (hair_dynamics.h), and the guide table made from simulated points brought back
// to the rest space (pts layout of the guides).
struct HairSim** hair_runtime_sim(struct HairRuntime* rt);
void hair_runtime_set_guides(struct HairRuntime* rt, const Hair* h, const Mesh* m, const vec3* rest_pts);
// While a sculpt stroke adds or deletes guides the children's table is kept (made again once, at the end): hold on/off.
// Children pointing past the guides skip those (hair_gen.h).
void hair_hold_children(Hair* h, bool hold);

// Strands of a hair on the CPU: `segments` + 1 points per strand, in the surface object's space, deformed by
// def (the deformed surface's vertex positions, NULL: at rest). Children (all, or the display fraction with
// viewport) or, without children, the guides themselves. Returns how many strands; *pts malloc'd
// (segments + 1 per strand), *radius per point (NULL to skip). The same math as the GPU (hair_gen.h).
uint32_t hair_eval_strands(const Hair* h, const Mesh* rest, const vec3* def, int segments, bool viewport, bool render,
                           vec3** pts, float** radius);
// The roots of the strands hair_eval_strands makes (the same order and count for the same viewport flag): their rest
// triangle (UINT32_MAX: not attached), barycentric coordinates (weights of corners 1 and 2) and seed.
typedef struct HairRoots {
    uint32_t count;
    uint32_t* tri;
    float (*bary)[2];
    uint32_t* seed;
} HairRoots;
bool hair_strand_roots(const Hair* h, bool viewport, HairRoots* out);
// A triangle budget per hair for the viewport's ribbons (0: none; the Real-Time engine and the Rendered view set it while
// they convert, main thread): the viewport flag of hair_eval_strands and hair_strand_roots keeps the first
// hair_strand_cap(h) strands (the children are in a random order: an even sample), 2 triangles per segment.
extern uint32_t hair_viewport_tri_budget;
uint32_t hair_strand_cap(const Hair* h); // 0: no cap
// The strands of the viewport: every one of the display fraction (the guides without children), and under the cap.
uint32_t hair_viewport_strands_all(const Hair* h);
uint32_t hair_viewport_strands(const Hair* h);
void hair_roots_free(HairRoots* r);
// A strand's random number 0..1 (Hair Info's Random, the Principled Hair BSDF's randomization).
float hair_strand_random(uint32_t seed);
// Per-strand shading of the runtime (hair_shade.c caches it there): NULL until made.
struct HairShade** hair_runtime_shade(struct HairRuntime* rt);
// The runtime's buffer of n surface positions (hair_surface_def) and its key (0: not filled); NULL without memory.
vec3* hair_runtime_surface_def(struct HairRuntime* rt, uint32_t n, uint64_t** key);
// Instances on the CPU: 12 floats (3 rows of a 3x4 matrix) per instance in the surface's space, and the group of
// each object (obj_start, from the children table). Returns the instance count; *mats malloc'd.
uint32_t hair_eval_instances(const Hair* h, const Mesh* rest, const vec3* def, bool viewport, float** mats,
                             uint32_t obj_start[HAIR_MAX_INSTANCE_OBJECTS + 1]);
// The modifier parameters as the GPU reads them (hair_gen.h's HairGenParams: the active modifiers of the viewport
// or the render, in order). Returns how many floats.
int hair_gen_params(const Hair* h, bool render, float* out, int cap);

// The guides' points from the rest surface to the deformed one (to_rest false: def must not be NULL to move them),
// or back: each guide turned with its root triangle. in and out: pts layout, distinct arrays.
void hair_guides_map(const Hair* h, const Mesh* rest, const vec3* def, const vec3* in, vec3* out, bool to_rest);
// The vertices of a surface triangle (Mesh.rindices / 3).
void hair_tri_vertices(const Mesh* m, uint32_t t, uint32_t v[3]);
// Each guide's root frame on the posed surface in world space (its triangle's hair_tri_frame, deformed by def or at
// rest, turned by world): 4 floats per guide (a quaternion x y z w); the identity's axes for unattached guides.
void hair_guide_frames(const Hair* h, const Mesh* rest, const vec3* def, mat4 world, float* q);

// --- Presets (Add > Hair) ---
typedef enum HairPreset { HAIR_PRESET_EMPTY = 0, HAIR_PRESET_FUR, HAIR_PRESET_LONG, HAIR_PRESET_SCATTER, HAIR_PRESET_COUNT } HairPreset;
const char* hair_preset_name(int preset); // msgid
// Guides and settings of a preset on a surface at rest (Empty: none; Fur: short guides everywhere; Long hair: long
// drooping guides on the upward faces; Scatter: instances, no guides).
void hair_build_preset(Hair* h, const Mesh* surface, int preset);
// Grows n guides of `length` along the normals at random roots (count points each), on faces whose normal z is at
// least min_up (-1: all). Returns how many were added.
int hair_grow_guides(Hair* h, const Mesh* surface, int n, float length, int points, float min_up, float droop, uint32_t seed);

// --- Files (.tlend v37) ---
void hair_write_text(FILE* f, const Hair* h);
bool hair_read_text(FILE* f, Hair* h); // h reset first

// --- Renaming and removing objects ---
void hair_objects_renamed(struct Scene* s, const char* old_name, const char* new_name);

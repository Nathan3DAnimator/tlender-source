// Voronoi fracture of a mesh (the geometry of the destruction, no scene, no UI): Blender's Cell Fracture and the
// material patterns of RayFire / Houdini's RBD Material Fracture, written from scratch.
//
// How it works: the sites (points) make Voronoi cells, each a convex polytope (a box clipped by the bisector planes of
// its neighbours, until the security radius covers it). For each cell the faces of the mesh near it (a grid of their
// bounds) are clipped by the cell's planes (Sutherland-Hodgman on shared vertices); the interior faces ("caps") are
// built on each face of the cell from the cut chains (Weiler-Atherton on the convex face: chains, then the face's
// boundary between them), so every piece of a closed mesh is closed and the volumes add up to the mesh's. Cells run in
// parallel (tl_parallel_for). Open meshes are closed first (boundary loops filled, or a sheet solidified).
//
// Material patterns (FracturePattern): stone / concrete (noise on the interior faces and edges), glass (radial shards
// and rings around the impact), wood (cells stretched along the grain: an affine map keeps the planes planes),
// metal (few pieces, a dent at the impact), plain (Blender's flat cells).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

typedef enum FractureSource {
    FRAC_SRC_VOLUME = 0,    // random inside the mesh (rejection against its volume)
    FRAC_SRC_BOUNDS = 1,    // random in the bounding box (cells at the border are partly empty)
    FRAC_SRC_VERTS = 2,     // the mesh's own vertices (Blender's Own Verts), at most `count`
    FRAC_SRC_IMPACT = 3,    // concentrated at the impact point (density falls with the distance)
    FRAC_SRC_POINTS = 4,    // given by the caller (particles, child vertices, the "break here" tool)
    FRAC_SRC_COUNT
} FractureSource;

typedef enum FracturePattern {
    FRAC_PAT_STONE = 0,     // stone / concrete: noise on the interior faces and edges
    FRAC_PAT_GLASS = 1,     // glass: radial shards and rings around the impact, flat interior
    FRAC_PAT_WOOD = 2,      // wood: splinters stretched along the grain
    FRAC_PAT_METAL = 3,     // metal: few pieces, jagged tears, a dent at the impact
    FRAC_PAT_PLAIN = 4,     // flat Voronoi cells (Blender's Cell Fracture)
    FRAC_PAT_COUNT
} FracturePattern;

typedef enum FractureRecurse { FRAC_REC_RANDOM = 0, FRAC_REC_BIG = 1, FRAC_REC_SMALL = 2, FRAC_REC_IMPACT = 3 } FractureRecurse;

typedef struct FractureSettings {
    uint8_t source;         // FractureSource (Volume)
    uint8_t pattern;        // FracturePattern (Stone)
    int count;              // 100 pieces (Blender's Source Limit)
    int seed;               // 0
    float point_noise;      // 0..1: jitter of the points (Blender's Noise)
    vec3 cell_scale;        // (1, 1, 1): the cells' shape (Blender's Scale)
    float margin;           // 0.001 m gap between the pieces (Blender's Margin)
    bool split_islands;     // true: disconnected parts of a cell become pieces of their own
    // Impact (glass, metal, Impact source, recursion near the impact; the "break here" tool sets it)
    bool use_impact;
    vec3 impact;            // in the mesh's space
    vec3 impact_normal;     // the side it came from (glass plane, metal dent): unit
    float impact_radius;    // 0: a quarter of the size
    float impact_power;     // 2: how much the points concentrate (Impact source)
    // Interior faces
    float noise;            // amplitude of the noise on the interior faces, fraction of the mean piece size (stone 0.06)
    float noise_scale;      // features per piece size (2)
    float edge_noise;       // amplitude on the interior edges, fraction of the piece size (stone 0.03)
    float detail;           // subdivision of the noisy interior: edges up to detail * piece size (0.3)
    float uv_scale;         // interior UVs: planar, units per meter (1)
    int interior_slot;      // material slot of the interior faces (-1: one after the mesh's last slot)
    // Wood
    vec3 grain;             // grain direction (unit; (0, 0, 1))
    float grain_stretch;    // 5: cells this many times longer along the grain
    // Glass
    int glass_rays;         // 12 radial cuts
    int glass_rings;        // 5 rings
    // Metal
    float dent_depth;       // 0.05 m pushed in at the impact
    // Recursion (Blender's): pieces broken again
    int recursion;          // 0 levels
    int recursion_count;    // 8 points per broken piece (Blender's Recursion Source Limit)
    float recursion_chance; // 0.25
    uint8_t recursion_select; // FractureRecurse (Big)
    int recursion_clamp;    // 1000 pieces at most (0: no limit)
    // Open meshes
    float sheet_thickness;  // a sheet (no volume) is solidified this thick before (0: 1% of the size)
} FractureSettings;

void fracture_settings_defaults(FractureSettings* fs);
// The defaults of a pattern on top of fs (count, noise, source...): the presets.
void fracture_settings_pattern(FractureSettings* fs, int pattern);
const char* fracture_pattern_name(int pattern); // msgid
const char* fracture_source_name(int source);   // msgid
// Settings as "count=100;seed=0;..." (files and tests); unknown names are skipped.
int fracture_settings_params(const FractureSettings* fs, char* out, int cap);
void fracture_settings_set_params(FractureSettings* fs, const char* list);

typedef struct FracturePiece {
    Mesh mesh;              // in the input's space, minus `center` (the piece's centre of mass)
    vec3 center;            // in the input's space
    double volume;          // m^3 (input space)
    float size;             // bounding box diagonal
    int cell;               // the site it came from
    int level;              // recursion level (0: the first fracture)
    int parent;             // its cluster: an id shared by the pieces cut from the same first level piece (-1: none)
} FracturePiece;

// Two pieces touching across an interior face: the glue.
typedef struct FractureContact {
    int a, b;               // pieces
    float area;             // m^2 of the shared interior face
    vec3 point;             // centroid of the contact (input space)
    vec3 normal;            // from a to b
    int level;              // the recursion level of the cut (0: between first level cells)
} FractureContact;

typedef struct FractureResult {
    FracturePiece* pieces;
    int count;
    FractureContact* contacts;
    int contact_count;
    int interior_slot;      // the slot the interior faces use
    double input_volume;    // of the (closed) input
    bool closed_input;      // the input was closed already (false: filled or solidified first)
    int failed_faces;       // cell faces whose interior could not be closed (bad input): pieces may be open
    double ms;
    int dropped;            // cells left with no volume (slivers)
    double dropped_volume;
} FractureResult;

// The points of fs->source (VOLUME, BOUNDS, VERTS, IMPACT; and the glass rings) for the mesh: returns how many (at most
// cap). POINTS returns 0 (the caller has them).
int fracture_points(const Mesh* m, const FractureSettings* fs, vec3* out, int cap);
// Fractures m with the points (NULL: fracture_points). The pieces are in m's space. task_id (tasks.h, 0) gets the
// progress. False with a message (no points, no memory, cancelled).
bool fracture_mesh(const Mesh* m, const FractureSettings* fs, const vec3* points, int npoints, FractureResult* out,
                   int task_id, char* err, int cap);
void fracture_result_free(FractureResult* r);

// Signed volume and centroid of a closed mesh (divergence theorem over its triangles).
double fracture_mesh_volume(const Mesh* m, vec3* centroid);
// Boundary edges (edges with one face) and non-manifold edges (three and more): 0 and 0 for a closed mesh.
void fracture_mesh_open_edges(const Mesh* m, int* boundary, int* nonmanifold);

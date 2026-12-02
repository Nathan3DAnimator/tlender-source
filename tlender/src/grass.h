// Grass fields: millions of blades on a surface, made and animated on the GPU (grass_gpu.c, shaders/grass.vert) from a
// table of roots, the same blades in the render (grass_render.c) from the shared kernel (grass_kernel.h).
//
// A mesh object with the Grass Field modifier (MOD_GRASS, the settings in the modifier: grass_settings.h) grows grass.
// Its runtime (by the modifier's uid) keeps:
//   - the roots: sampled on the evaluated mesh's triangles by density (blades per m^2), a vertex group, an image's red
//     channel and clumps; sorted into square tiles of the object's XY plane, each tile's roots in random order with
//     a rank u = i / count (a prefix of a tile is a uniform share of it: the level of detail draws a prefix). 16 bytes
//     per root: object space position and a word with the octahedral normal and the rank.
//   - per frame (SimType "GRASS", stage FIELDS): the parameters (GKP_*, with the time), the wind grid (the scene's
//     force fields, physics.h, at the blades' height: 32 x 32 over the field) and the trampled grid (objects that pass
//     push and flatten the grass; it stands back up in `recover` seconds; reset when the frame jumps).
// The plan of a view (grass_plan): the tiles in the frustum, how many of each one's blades to draw (the density kept
// at its nearest distance, under the view's budget) and with how many segments (4 tiers); the GPU draws the plan with
// one multi-draw, the render turns it into triangles.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "grass_settings.h"
#define GRASS_PARAMS 48 // = GKP_SIZE (grass_kernel.h)
#define GRASS_TIERS 4   // = GK_TIERS
#include "math3d.h"

struct Scene;
struct Modifier;

typedef struct GrassTile {
    uint32_t first, count; // its roots
    vec3 lo, hi;           // object space bounds of the roots (without the blades' height)
} GrassTile;

typedef struct GrassField {
    const struct Scene* scene;
    uint32_t uid;
    int object;              // the surface's object (this frame)
    bool seen;               // touched by the last evaluation
    // roots (16 bytes each: x, y, z, packed word) in tile order
    float* roots;
    uint32_t root_count;
    GrassTile* tiles;
    int tile_count, tiles_x, tiles_y;
    float tile_size;
    vec3 lo, hi;             // the roots' bounds (object space)
    uint64_t roots_key;
    uint32_t roots_rev;      // bumped when the roots change (the GPU uploads them again)
    double ms_roots;
    // per frame
    float params[GRASS_PARAMS];
    float* wind;             // 4 floats per cell (x, y, 0, 0)
    int wind_nx, wind_ny;
    uint32_t wind_rev;
    uint32_t* trample;       // packed per cell (gk_unpack_trample)
    float* trample_f;        // the state: push x, push y, flatten per cell
    int trample_nx, trample_ny;
    float trample_origin[2], trample_cell;
    uint32_t trample_rev;
    int last_frame;
    bool trample_active;     // something touches it (or it is still standing back up)
    struct PhysWorld* world; // the force fields (made on first use)
    double ms_frame;
    GrassSettings set;       // the settings of the last evaluation (the GPU's and render's copy)
} GrassField;

// The level of detail and culling of a view (viewport or render camera)
typedef struct GrassView {
    vec3 eye;              // world
    float planes[6][4];    // world: inside where dot(n, p) + d >= 0
    int nplanes;           // 0: no culling
    float lod_mult;        // the LOD distance multiplier (render: render_lod)
    double max_blades;     // budget (0: the field's own)
    double max_tris;       // budget in triangles (render), 0: none
} GrassView;

typedef struct GrassDraw {
    uint32_t first, count; // roots
    int tier;              // segments: the field's segments of that tier (grass_segments)
} GrassDraw;

void grass_sim_register(void); // sim_registry.c

// Fields of the scene (one per Grass Field modifier, after an evaluation)
int grass_field_count(const struct Scene* s);
GrassField* grass_field_at(const struct Scene* s, int i);
GrassField* grass_field_of_object(const struct Scene* s, int object);
// Evaluates every field now (the scene evaluated at its current frame): what the SimType does in scene_evaluate.
void grass_evaluate(struct Scene* s);

// The view planes of a column major view-projection (Vulkan clip: 0 <= z <= w).
void grass_view_from_viewproj(GrassView* v, mat4 viewproj, vec3 eye);
// The plan of a field in a view: the tiles to draw (out, cap entries), the share kept (*scale, applied to the density
// on the GPU too) and the blades and triangles it makes. Returns the number of draws.
int grass_plan(const GrassField* f, mat4 model, const GrassView* v, GrassDraw* out, int cap, float* scale, double* blades,
               double* tris);
int grass_segments(const GrassField* f, int tier);
// Triangles of a blade of `segs` segments (a pointed tip: one less).
int grass_blade_tris(const GrassField* f, int segs);
// The density kept at a distance (gk_lod_keep) with the view's multiplier.
float grass_keep(const GrassField* f, float d, float lod_mult);

// The root record's packed word: its normal and rank (gk_root_normal / gk_root_rank)
vec3 grass_root_normal(uint32_t word);
float grass_root_rank(uint32_t word);

// A blade on the CPU (the same as the GPU's): its points (2 * (segs + 1), strip order) and normals in object space.
// wscale: the width factor of the level of detail. Returns false when the root is out of range.
bool grass_blade_points(const GrassField* f, uint32_t root, int segs, float wscale, vec3* pts, vec3* nrm, vec3* col);

typedef struct GrassStats {
    uint32_t roots;
    int tiles;
    double ms_roots, ms_frame;
    size_t memory;
    bool wind_fields, trampled;
} GrassStats;
void grass_stats(const struct Scene* s, int object, GrassStats* out);

// Adds a field: a ground of `size` m (subdivided, gentle hills when hills > 0) with a Grass Field modifier and a soil
// material. Returns the object or -1.
int grass_add_field(struct Scene* s, vec3 at, float size, float hills, const GrassSettings* g);
// Puts a Grass Field modifier on a mesh object (the settings, or the defaults). Returns the modifier index or -1.
int grass_add_to_object(struct Scene* s, int object, const GrassSettings* g);
// The modifier settings of an object's field (NULL: none).
GrassSettings* grass_settings_of(struct Scene* s, int object);

// Presets of the settings (the ones Add > Simulation > Vegetation makes)
typedef enum GrassPreset {
    GRASS_PRESET_LAWN = 0,   // short, dense, even
    GRASS_PRESET_MEADOW,     // taller, varied, dry patches, flowers' colors
    GRASS_PRESET_WILD,       // tall and wavy, very varied
    GRASS_PRESET_DRY,        // dry savanna grass
    GRASS_PRESET_COUNT
} GrassPreset;
void grass_preset(GrassSettings* g, int preset);
const char* grass_preset_name(int preset); // msgid

// Rain (rain.c, rain_gpu.c; the kernel side in kernel/kernel_rain.h), as the "Easy Rain" kits of real-time engines:
// the drops fall around the camera (drawn on the GPU from a hash: no simulation state, any frame at once), stop where
// the scene's surfaces are and splash there; the surfaces the rain reaches get wet over time, water gathers in puddles
// where it really would, runs down the slopes and drips from the edges where the flow leaves a roof (the valleys of a
// corrugated sheet), and the puddles ripple.
//
// How the scene is "seen by the rain": the visible meshes rasterized from above along the rain's direction into a
// height map over the rain's area (the first surface the rain meets: below a roof it is dry). On that map: the puddles
// (priority-flood filling of the surfaces' small depressions, plus a micro relief so flat ground puddles in places),
// the flow accumulation (where the water runs) and the drip points (where much flow leaves an edge). The kernel reads
// the maps as images by world position (KD_RAIN_*): a point is wet when it is not below the rain's first surface.
// Materials get wet through the rain's nodes (Wet Surface, Rain Info) or all at once ("Wet every material": the
// closure of every surface is post-processed: darker, glossier, a water coat, puddles with ripples).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;
struct View3D;

typedef struct RainSettings {
    bool enabled;
    float intensity;     // mm/h: 1 drizzle, 5 light, 20 moderate, 50 heavy, 100 storm
    float drop_size;     // mm (diameter of the big drops: the streaks' width)
    float wind_dir;      // radians (the direction the wind blows to, 0: +X)
    float wind_speed;    // m/s (tilts the rain)
    float radius;        // m: drops are drawn this far around the camera
    float brightness;    // how visible the streaks are
    float streak_length; // scale of the streaks' length (the camera's motion blur look)
    float area;          // m: side of the square the maps cover (0: the visible meshes' bounds)
    int resolution;      // cells across the maps (256..4096)
    float start_frame;   // the rain starts at this frame (surfaces dry before)
    float wet_time;      // s until the surfaces are fully wet
    float puddle_time;   // s until the puddles are full
    float wetness;       // 0..1: how wet the surfaces get
    float puddles;       // 0..1: how much water the puddles hold
    float puddle_depth;  // m: depth of a full puddle (the micro relief's height)
    float puddle_scale;  // m: size of the micro relief (where puddles form on flat ground)
    float splashes;      // 0..1: splashes where drops hit
    float drips;         // 0..1: drips from the edges
    float streaks;       // 0..1: water running down the slopes
    float ripples;       // 0..1: rings on the puddles
    float mist;          // 0..1: the rain's haze (the World's volume)
    bool wet_all;        // every material gets wet (closure post-process), not only the ones with rain nodes
    bool static_map;     // the maps are made only on request (animated scenes: no re-rasterizing every frame)
    int seed;
    // wave 0.10 (.tlend v86, the "rain2" line)
    float dry_time;      // s until a surface the rain no longer reaches (a roof moved over it) is dry again
    float drops;         // 0..1: drops on the walls and windows the rain reaches, running down (with "wet every material")
    float drop_scale;    // m: size of those drops (the cells of the Rain Drops texture)
    // wave 0.11 (.tlend v87, the "rain3" line)
    int kind;            // RAIN_KIND_RAIN, RAIN_KIND_SNOW (flakes falling slowly and fluttering, a cover gathering)
    bool use_fields;     // the drops and flakes follow the scene's force fields (wind, turbulence, vortex...)
    float field_weight;  // how much: the fields' acceleration over 1 s is the air velocity they drift with
    float flake_size;    // mm: the snow flakes
    float sway;          // 0..1: the flakes' fluttering (side to side as they fall)
    float snow_cover;    // 0..1: snow gathering on the surfaces it reaches (facing up), growing with time
    float cover_time;    // s until the cover is full
    float cover_angle;   // radians: surfaces steeper than this get no snow
    float cover_height;  // m: no snow below this height (world z)
    bool snow_all;       // every material gets the snow cover (as wet_all)
    float splash_scale;  // the splashes' size (the surface and the drop's angle shape them)
    bool own_wet;        // objects that move keep their own wetness (rain_obj.c): wet where the rain reached them, drying slowly
    float drop_physics;  // 0..1: drops running on the moving objects, simulated (gravity, the surface's acceleration, sticking)
} RainSettings;

enum { RAIN_KIND_RAIN = 0, RAIN_KIND_SNOW = 1 };

// An object under the rain (Object.rain, wave 0.11): how it gets wet and dries. Auto: an object that moves (an
// armature deforms it, or it changes while the timeline plays) keeps its own wetness and drops (rain_obj.c); one that
// stays is wet by the map (the first surface the rain meets at each place).
enum { OBJ_RAIN_AUTO = 0, OBJ_RAIN_OWN = 1, OBJ_RAIN_MAP = 2, OBJ_RAIN_DRY = 3 };
typedef struct ObjectRain {
    uint8_t mode;        // OBJ_RAIN_*: auto, always its own wetness, always the map's, never wet (a sheltered thing)
    float dry_time;      // s until dry once out of the rain (0: the rain's Drying Time)
    float porosity;      // 0..1: soaks the water in: wets faster, dries slower, darker (cloth, wood, fur); 0: glass, metal
} ObjectRain;
void object_rain_default(ObjectRain* o);

void rain_settings_default(RainSettings* r);
// The drops drawn around the camera for these settings (the viewport's and the render's).
int rain_drop_count(const RainSettings* r);
// The drops' fall speed (m/s): the terminal velocity of a drop of that diameter (Gunn & Kinzer, fit by Atlas).
float rain_fall_speed(float drop_mm);
// The fall speed of what falls (m/s): the drops' (rain_fall_speed) or the snow flakes' (~1 m/s).
float rain_particle_speed(const RainSettings* r);
// The rain's direction of travel (normalized: down, tilted by the wind).
vec3 rain_direction(const RainSettings* r);
// Seconds since the rain started at that frame (0 before), and the wetness / puddle fill (0..1) it reached on the
// surfaces that were there since it started (rain_wet_max: the wetness once fully wet).
float rain_elapsed(const struct Scene* s);
float rain_wet_level(const struct Scene* s);
float rain_wet_max(const struct Scene* s);
float rain_puddle_level(const struct Scene* s);

// --- The maps (rain.c) ---
typedef struct RainDrip {
    float x, y, z;      // the edge it drips from
    float ground;       // the height it falls to
    float rate;         // drops per second
} RainDrip;

typedef struct RainMap {
    int w, h;           // cells
    float x0, y0;       // world position of cell (0, 0)'s corner (in the rain's sheared frame)
    float cell;         // m
    float shear_x, shear_y; // the rain's slant: a point (x, y, z) is in cell ((x + shear_x z - x0) / cell, ...)
    float zmin, zmax;   // heights of the map (the encoding range)
    float* height;      // w x h: the first surface the rain meets (-inf: none: zmin)
    float* puddle;      // w x h: puddle depth (m) when full
    float* flow;        // w x h: flow accumulation, 0..1 (log)
    float* exposure;    // w x h: 0..1 near walls and edges (the splash line)
    // The wetness mask (wave 0.10): where the first surface changed while the timeline played (an object moved into
    // the rain, a roof moved over the ground), the time it changed and how wet (a fraction of the rain's wetness) the
    // surfaces were then: the new top gets wet from there, the surface it covered dries from there. Untouched cells:
    // wet_since 0 (wet since the rain started).
    float* wet_since;   // w x h: rain seconds (rain_elapsed) of the change, 0: since the rain started
    uint8_t* wet0;      // w x h: the wetness then (0..255)
    float* covered;     // w x h: height of the surface the new top covers (-FLT_MAX: none)
    // The moving objects' layer (wave 0.11): the highest of their surfaces in each cell, rasterized on every call (no
    // puddles, flow or wetness mask of their own). The rain's first surface is the higher of height and dyn.
    float* dyn;         // w x h (-FLT_MAX: none)
    int dyn_box[4];     // the cells written last time: x0, y0, x1, y1 (x0 > x1: none)
    RainDrip* drips;
    int drip_count;
    uint64_t key;       // what it was made from
    int revision;       // bumped when remade or updated
    double seconds;     // time to make it (the last full build)
    double update_ms;   // the last update (full or in place)
    int triangles;      // rasterized
    int updates;        // in-place updates (around what moved) since the last full build
} RainMap;

// The scene's map (made when missing, updated in place around the objects that moved or deformed, made again when the
// settings or the area change; with static_map only when missing or after rain_map_invalidate). NULL without rain.
// Main thread. rain_map_get waits for a build on the worker (renders, tests); rain_map_get_live (the viewports, every
// frame) never waits: a big change is made on a worker thread while the map of before is used, and the result is
// swapped in by a later call.
const RainMap* rain_map_get(struct Scene* s);
const RainMap* rain_map_get_live(struct Scene* s);
bool rain_map_building(const struct Scene* s); // a build on the worker not swapped in yet
// The object moves under the rain (wave 0.11): deformed by an armature (in the map's dynamic layer, not in the static
// map), or it changed while the timeline played (it stays in the static map). Either keeps its own wetness.
bool rain_map_object_moving(const struct Scene* s, int object);
// A new revision with no cells changed (the objects' section of the block changed: rain_obj.c), so the viewports and
// the real-time engine upload the block's head again.
void rain_map_touch(struct Scene* s);
void rain_map_invalidate(struct Scene* s);
void rain_map_free_all(void);
void rain_scene_freed(const struct Scene* s); // scene_clear: the scene's map, objects and worker build go
// The scene's map bounds without making it (NULL when not made yet).
const RainMap* rain_map_peek(const struct Scene* s);
// Rows of the map changed since revision `since` (*y0 > *y1: none). False when it can't tell (a full build, or too old):
// everything changed.
bool rain_map_rows_since(const struct Scene* s, int since, int* y0, int* y1);
// Height of the rain's first surface above a point (heightmap lookup in the sheared frame; zmin outside the map): the
// static map's or a moving object's, the higher.
float rain_map_height(const RainMap* m, vec3 p);
// How much the rain reaches a surface point with normal N (0..1): the kernel's test (the top surfaces, and the walls
// facing the rain a step outside them), for the objects' own wetness (rain_obj.c).
float rain_map_reach(const RainMap* m, const RainSettings* r, vec3 p, vec3 N);
// Whether the rain reaches a point (not under cover), with the tolerance the kernel uses.
bool rain_map_exposed(const RainMap* m, vec3 p);

// The rain's block in kfloats (KD_RAIN_DATA, kernel/kernel_rain_types.h): a header (the settings, the levels, the
// time) and RAIN_CELL_WORDS words per cell of the map. rain_block_floats: its size (0 without a map);
// rain_kernel_data writes all of it, rain_kernel_header the header only (every frame: the time, the levels),
// rain_kernel_rows the cells of rows y0..y1 (an update in place).
// The block: [header RAIN_DATA_SIZE][the objects' section (rain_obj.c: the moving objects' wetness and drops, rewritten
// every frame)][cells]; rain_head_floats is the header and the objects' section (what a frame rewrites), the cells
// start there (RAIN_CELLS_AT).
int rain_block_floats(const struct Scene* s);
int rain_head_floats(const struct Scene* s);
void rain_kernel_data(const struct Scene* s, float* block);
void rain_kernel_header(const struct Scene* s, float* block);
void rain_kernel_rows(const struct Scene* s, float* block, int y0, int y1);
void rain_kernel_objects(const struct Scene* s, float* block); // the objects' section (every frame, with the header)

// --- Context of the compiler (like the sky's): whether materials get the rain's post-process (wet_all) ---
void rain_context_set(const struct Scene* s);
void rain_context_clear(void);
bool rain_context_wet_all(void);
bool rain_context_snow_all(void); // snow on every material (the same instruction as wet_all)
// The scene has moving objects with their own wetness (rain_obj.h): only then the materials read the "tl_rain"
// attribute (an attribute in the scene costs the real-time engine its objects added in place).
bool rain_context_moving(void);

// A hash of what the renderers see of the rain (the settings, the maps' revision, the levels), for the viewport's
// hash. rain_structure_key: only what the scene's conversion depends on (on, "wet every material", the map's size):
// the real-time engine rewrites the rain's block in place for anything else.
uint64_t rain_scene_key(const struct Scene* s);
uint64_t rain_structure_key(const struct Scene* s);

// The wind the drops and flakes drift with (m/s, world): the rain's own (direction and speed). The hook for a scene's
// wind (the storm's): add it here and every user of the rain (the map's slant, the drops, the flakes) follows.
vec3 rain_scene_wind(const struct Scene* s);
// The falling drops' and flakes' direction with that wind (the map keeps the rain's own: a gust doesn't remake it).
vec3 rain_drop_direction(const struct Scene* s);
// The drift of the air the scene's force fields make at a point (m/s), with use_fields (else zero): the fields'
// acceleration over 1 s, times field_weight. rain_fields_begin builds the fields' world of the scene at its frame (the
// final render's drops and the objects' drops call it once per frame).
void rain_fields_begin(const struct Scene* s);
vec3 rain_fields_drift(const struct Scene* s, vec3 p, float t);
// The fields' buffer for the GPU (rain_gpu.c): the particle kernel's system header (the weights) then the world
// buffer (fields only), and its key (0: no fields). NULL without fields.
const float* rain_fields_buffer(const struct Scene* s, int* count, uint64_t* key);

// Where drop i (of rain_drop_count) is at time t around the eye (the viewport's rain.vert does the same on the GPU):
// a hash moved along the rain's direction and wrapped in a box around the eye, the flakes fluttering, the fields'
// drift integrated along the fall. Its velocity (m/s) in *vel (NULL: not needed).
vec3 rain_particle_at(const struct Scene* s, int i, float t, vec3 eye, vec3* vel);
#define RAIN_FIELD_STEPS 6 // the fields' drift integrated in this many steps along the fall (rain.vert: the same)

// Presets (Adicionar > Simulação > Clima): the rain and a sky to go with it; the snow ones (wave 0.11) after.
typedef enum RainPreset { RAIN_PRESET_DRIZZLE, RAIN_PRESET_LIGHT, RAIN_PRESET_MODERATE, RAIN_PRESET_HEAVY, RAIN_PRESET_STORM,
                          RAIN_PRESET_SNOW_LIGHT, RAIN_PRESET_SNOW, RAIN_PRESET_BLIZZARD, RAIN_PRESET_COUNT } RainPreset;
const char* rain_preset_name(int p); // msgids
const char* rain_preset_tip(int p);
void rain_preset_settings(int p, RainSettings* r);
// Turns on the rain with a preset and sets the World's sky to go with it (storm / rain sky). False without memory.
bool rain_preset_apply(struct Scene* s, int p);

// Statistics (the panel).
typedef struct RainStats {
    int drops, splashes, drips;
    double map_ms;
    int map_w, map_h;
    int triangles;
    double update_ms; // the last update in place (around what moved)
    int updates;      // in place since the last full build
    bool building;    // a full build on the worker
} RainStats;
RainStats rain_stats(const struct Scene* s);

// --- The drops in the path tracers (render.c, the final render only: the viewports draw them on the GPU) ---
#define RAIN_RENDER_ATTR 20 // render.h's RENDER_TRI_ATTR
struct RenderCamera;
struct NodeTree;
// Triangles of the drops the camera sees (drops: rain_drop_count's), then writes them from tri `first` on with
// material kmat and object `object` (max_tris: the count).
int rain_render_count(const struct Scene* s, const struct RenderCamera* cam, int drops);
void rain_render_emit(const struct Scene* s, const struct RenderCamera* cam, int drops, float* verts, float* attr, uint32_t first,
                      int kmat, int object, int max_tris);
struct NodeTree* rain_render_material(const struct Scene* s); // malloc'd (water drops or snow flakes); the caller compiles and frees it

// The wave 0.11 settings by name ("kind=1 fields=0 ..."), the .tlend's "rain3" line. Unknown names are skipped.
int rain_settings_params(const RainSettings* r, char* out, int cap);
void rain_settings_set_params(RainSettings* r, const char* list);

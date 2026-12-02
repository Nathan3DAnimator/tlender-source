// Deformable terrain: sand, wet sand, earth, mud, snow and gravel (the Deformable Terrain modifier, granular_settings.h).
//
// The terrain stays a heightfield (a height per column over the terrain mesh's xy, the mesh deformed by it). Where
// something touches it (the colliders: objects with Collision, the rigid bodies, a deforming character) the top layer
// wakes up as MLS-MPM particles (kernel/granular_kernel.h) in tiles of 8x8 columns, simulated on a sparse grid on the
// GPU (granular_gpu.c) or the CPU (granular_mpm.c); a tile whose particles have come to rest goes back into the
// heightfield (their count becomes height: mass is conserved). The trails mode skips the particles: contact depth,
// rims and spring back on the heightfield alone (granular.c), cheap enough for big scenes.
//
// Two layers:
//   - GranularDomain: the simulation alone (columns, tiles, particles, the world buffer), no scene. Tests and
//     benchmarks drive it directly.
//   - The scene side (granular_scene.c): a domain per terrain modifier built from its mesh, the colliders made into
//     distance grids, the terrain mesh deformed, the attribute image, the real time cache and the bake (sim.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "granular_settings.h"
#include "math3d.h"

struct Scene;
struct Mesh;

#define GRAN_TILE 8           // columns per tile side
#define GRAN_MAX_COLLIDERS 16

// --- Settings ----------------------------------------------------------------------------------------------------------
void granular_settings_defaults(GranularSettings* gs, int material);
const char* granular_material_name(int material); // msgid
const char* granular_material_id(int material);   // "SAND", "MUD"...
int granular_material_from_id(const char* id);    // -1
// The settings that change the simulation (a change outdates the cache)
uint64_t granular_settings_hash(const GranularSettings* gs);

// The constitutive constants of the settings (wetness and cohesion mapped onto the model)
typedef struct GranularModel {
    int model;                 // GK_MODEL_*
    float mu, lambda;          // Pa
    float alpha;               // Drucker-Prager slope
    float friction;            // effective friction angle (radians)
    float cohesion;            // log strain shift (sand) / tension (mud)
    float theta_c, theta_s, xi;
    float yield_stress, viscosity;
    float density;
    float wave_speed;          // P-wave speed (m/s): the substep's CFL
} GranularModel;
void granular_model(const GranularSettings* gs, GranularModel* m);
// Substeps of a frame lasting frame_dt (the CFL of the wave speed and of the speed cap)
int granular_substeps(const GranularSettings* gs, float frame_dt);

// --- A collider made into a signed distance grid ------------------------------------------------------------------------
typedef struct GranularCollider {
    int nx, ny, nz;
    vec3 origin;          // local position of sample (0, 0, 0)
    float cell;
    float* sdf;           // nx ny nz (m, < 0 inside)
    float* vel;           // NULL (rigid) or 3 per sample (world m/s)
    mat4 world0, world1;  // local -> world at the frame's start and end
    float friction;
    float thickness;
    int object;
    uint64_t key;         // what the grid was made from
    bool feedback;        // a dynamic body: the grains push it back (gd_collider_force)
} GranularCollider;
// The grid of a triangle mesh (positions in the collider's local space) at `cell`, band of `band` cells around it;
// the sign by the parity of crossings along z (closed meshes; open ones are thin shells of `thickness`). vel (may be
// NULL): a velocity per vertex, interpolated at the closest point. Threads. False without memory.
bool granular_collider_build(GranularCollider* c, const vec3* pos, const vec3* vel, int nverts, const uint32_t* tris,
                             int ntris, float cell, int band);
void granular_collider_free(GranularCollider* c);
float granular_collider_sample(const GranularCollider* c, vec3 local); // trilinear (tests)

// --- The domain --------------------------------------------------------------------------------------------------------
typedef struct GranularStepStats {
    int substeps;
    int particles;
    int blocks;            // grid blocks in the last substep
    int tiles_active;
    int woke, settled;     // tiles this frame
    int spawned, removed;  // particles this frame
    double ms_total, ms_mpm, ms_gpu;
    bool gpu;
} GranularStepStats;

typedef struct GranularDomain GranularDomain;

// A terrain of nx * ny columns of `cell` meters, column (0, 0)'s corner at origin.xy; heights (nx * ny, row-major from
// y = 0) at rest. NULL without memory.
GranularDomain* gd_create(int nx, int ny, float cell, vec3 origin, const float* heights);
void gd_free(GranularDomain* d);
GranularDomain* gd_copy(const GranularDomain* d);   // the whole state (checkpoints)
size_t gd_memory(const GranularDomain* d);
void gd_set_settings(GranularDomain* d, const GranularSettings* gs); // the model and the substep's limits
void gd_set_gravity(GranularDomain* d, vec3 g);
void gd_set_use_gpu(GranularDomain* d, bool gpu);
// Colliders of the next frame (copied; their grids are shared by reference until gd_step_frame returns)
void gd_set_colliders(GranularDomain* d, const GranularCollider* const* c, int n);
// A field acceleration grid (m/s^2, 3 floats per cell; NULL: none)
void gd_set_fields(GranularDomain* d, const float* acc, int nx, int ny, int nz, vec3 origin, float cell);
// One frame: wake the tiles the colliders reach, the substeps, settle the quiet tiles, the attributes.
void gd_step_frame(GranularDomain* d, float frame_dt, GranularStepStats* st);

// Columns and tiles
int gd_nx(const GranularDomain* d);
int gd_ny(const GranularDomain* d);
float gd_cell(const GranularDomain* d);
vec3 gd_origin(const GranularDomain* d);
const float* gd_heights(const GranularDomain* d); // the surface (the bed plus the active particles' volume)
const float* gd_rest(const GranularDomain* d);
const float* gd_bed(const GranularDomain* d);     // the static part (= the surface where no tile is awake)
const uint8_t* gd_attrs(const GranularDomain* d); // 4 per column: disturbance, depth, age, wetness (the image)
float gd_height_at(const GranularDomain* d, float x, float y); // bilinear surface
int gd_tiles_active(const GranularDomain* d);
// Tiles changed by the last frame (a bit per tile, the mesh deformation only redoes those)
const uint8_t* gd_tiles_dirty(const GranularDomain* d);
int gd_tiles_x(const GranularDomain* d);
int gd_tiles_y(const GranularDomain* d);

// Particles: 36 floats each (GKP_* in kernel/granular_kernel.h)
int gd_particle_count(const GranularDomain* d);
const float* gd_particles(GranularDomain* d); // brought from the GPU first when it holds them
vec3 gd_particle_pos(GranularDomain* d, int i);
float gd_spacing(const GranularDomain* d);
// Tests and the demo: fills a box with particles at the spacing (the columns under it keep their heights), wakes the
// tiles it covers. Returns the particles added.
int gd_spawn_box(GranularDomain* d, vec3 lo, vec3 hi);
// Same for a vertical cylinder (center xy, radius, z range)
int gd_spawn_cylinder(GranularDomain* d, float cx, float cy, float r, float z0, float z1);
// Wakes the tiles covering a world box (the scene does this from the colliders); the layer spawned per column
void gd_wake_box(GranularDomain* d, vec3 lo, vec3 hi);
// Settles every tile now (the volume of their particles back into the columns)
void gd_settle_all(GranularDomain* d);
// Mass: columns (heights above the reference times the density) plus particles, in m^3 of rest material
double gd_total_volume(GranularDomain* d);
// Never wakes particles (trails only); keeps them otherwise
// Two-way coupling: the mean force (N) and torque about `center` (N m) the grains put on the collider of `object`
// (one with feedback) over the last frame. False when it had no feedback slot.
bool gd_collider_force(const GranularDomain* d, int object, vec3 center, vec3* force, vec3* torque);
void gd_set_mode(GranularDomain* d, int mode);

// The packed state of a frame for the cache: heights, attributes, tiles and the particles (all of it: restoring it
// and stepping on gives the same frames). Returns a malloc'd block (size in *bytes).
void* gd_pack(GranularDomain* d, size_t* bytes);
bool gd_unpack(GranularDomain* d, const void* data, size_t bytes);
// The display part only (heights, attributes, the particles' positions quantized): what a cached frame shows.
void* gd_pack_display(GranularDomain* d, size_t* bytes);
uint64_t gd_hash(GranularDomain* d); // the state's hash (tests: determinism)

// --- GPU (granular_gpu.c) ------------------------------------------------------------------------------------------------
// The device the solver uses (the renderer's, or the tests' headless one); NULL detaches. Without a device the CPU
// runs everything.
struct GranularGpu;
bool granular_gpu_attach(void* physical_device, void* device, void* queue, uint32_t family, char* err, int cap);
void granular_gpu_detach(void);
bool granular_gpu_available(void);

// --- Scene side (granular_scene.c) -------------------------------------------------------------------------------------
void granular_sim_register(void); // the SimType "GRANULAR" (sim_registry.c)
// Adds a Deformable Terrain modifier to a mesh object (settings of the material); returns its stack index or -1.
int granular_add_terrain(struct Scene* s, int object, int material);
// The object's terrain modifier settings, NULL without one
GranularSettings* granular_terrain_settings(struct Scene* s, int object);
// The runtime's domain of an object (NULL before its first evaluation)
GranularDomain* granular_terrain_domain(struct Scene* s, int object);
// A new uid for a settings copy (duplicated objects)
uint32_t granular_new_uid(void);
// Frames: the scene's evaluation steps them; this one jumps (sim catch_up)
int granular_catch_up(struct Scene* s, int frame);
bool granular_bake(struct Scene* s, int object, int task_id, char* err, int cap);
void granular_free_bake(struct Scene* s, int object);
void granular_reset(struct Scene* s, int object); // -1: all
// The attribute image's key of a terrain ("granular:<object>:attrs")
void granular_attr_key(const struct Scene* s, int object, char* out, int cap);
// Grains to draw: positions (xyz) and a size, of every terrain whose modifier shows in the viewport. Count returned,
// out malloc'd (4 floats each); max: at most this many (evenly skipped beyond).
int granular_display_grains(struct Scene* s, float** out, float** color, int max);
// The render's spheres (grains of the terrains that render): appended to the particles' (render.c)
struct ParticleSpheres;
void granular_render_spheres(struct Scene* s, bool render, struct ParticleSpheres* sp);
// The demo of the preset "Creature coming out of the ground" (also tlender_tests granular-scene): a terrain, a
// creature mesh rising from under it with an armature, a camera and a sun. Returns the terrain object.
int granular_demo_scene(struct Scene* s, int material);
// A terrain plane: a grid of `size` meters and `res` quads per side at `at`, with the modifier and a material
int granular_add_terrain_plane(struct Scene* s, vec3 at, float size, int res, int material);

// The domain back at rest (the terrain's heights, no particles)
void gd_reset(GranularDomain* d);
// A display block (gd_pack_display) read in place: false when it doesn't fit a domain of nx * ny columns
bool gd_display_parse(const void* data, size_t bytes, int nx, int ny, const float** heights, const uint8_t** attrs,
                      const float** grains, int* grain_count);
// The visible grains of the last frame (x y z radius each)
int gd_grains(const GranularDomain* d, const float** grains);
// The .tlend the scene came from (disk bakes go to "<file>_granular/<object>/"); "" for none
void granular_set_file_path(const char* path);
// What the terrain shows now (the live state or a cached / baked frame): the heights per column (NULL without a
// runtime), the column counts in *nx, *ny
const float* granular_shown_heights(struct Scene* s, int object, int* nx, int* ny);
// The preset's terrain (6 m) with a creature rising out of it (a skinned body on a 4-bone armature, Collision), at `at`;
// returns the terrain
int granular_add_creature(struct Scene* s, vec3 at, int material);

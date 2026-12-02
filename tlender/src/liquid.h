// Liquids (Blender's Fluid > Liquid, LiquiGen's liquid simulation): water, honey, lava, mercury, toothpaste, goo...
// A mesh object with a Liquid modifier of role Domain is the box the liquid lives in; Flow objects emit (inflow, fill
// once) or drain it (outflow); Effector objects are walls and obstacles, animated or deformed (characters), and rigid
// bodies that float. The domain's evaluated mesh is the liquid's surface (with the domain's material: the presets give
// it the Realistic Water material), its particles and the whitewater (spray, foam, bubbles) are drawn by the viewport
// and rendered as spheres.
//
// The simulation registers as the SimType "LIQUID" (sim.h, stage FIELDS): it advances one frame at a time while the
// timeline plays and keeps every frame's surface, display points and whitewater in a memory cache (compressed), with
// exact checkpoints of the particles for jumps (catch_up simulates from the last one); Bake fills the range in memory or
// on disk. The solver runs on the GPU (liquid_gpu.c) when the renderer gives one, else on the CPU (liquid_solver.c):
// both deterministic.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "liquid_settings.h"
#include "math3d.h"

struct Scene;
struct Mesh;
struct VolumeGridSet;

// Defaults of a role (Blender's, LiquiGen's where Blender has none).
void liquid_settings_defaults(LiquidSettings* ls, int role);
// Settings by name (the .tlend modifier line, tests): "resolution=64;flip_ratio=0.97;...". set_param returns false for an
// unknown name; liquid_params writes every setting of the role and returns the length.
bool liquid_set_param(LiquidSettings* ls, const char* name, const char* value);
int liquid_params(const LiquidSettings* ls, char* out, int cap);
const char* liquid_role_name(int role);    // msgid
uint32_t liquid_new_uid(void);

void liquid_sim_register(void);            // sim_registry.c

// --- Scene ----------------------------------------------------------------------------------------------------------
// The modifier index of the object's Liquid modifier (-1).
int liquid_modifier_of(const struct Scene* s, int object);
LiquidSettings* liquid_settings_of(struct Scene* s, int object); // NULL when the object has none
// Adds (or returns) the object's Liquid modifier with the role's defaults; returns the modifier index.
int liquid_add(struct Scene* s, int object, int role);
void liquid_remove(struct Scene* s, int object);
bool liquid_is_domain(const struct Scene* s, int object); // the object has a Liquid modifier of type Domain
int liquid_domain_count(const struct Scene* s);
int liquid_domain_object(const struct Scene* s, int i); // the i-th domain's object
// A setting changed (UI): the domain's cache is outdated (kept, drawn as outdated until simulated again).
void liquid_touch(struct Scene* s, int object);

// --- Runtime of a domain ---------------------------------------------------------------------------------------------
typedef struct LiquidStats {
    int particles, whitewater, fluid_cells, substeps, cg_iterations;
    int surface_verts, surface_faces;
    int frames_cached, checkpoints;
    size_t memory;
    double ms_step, ms_surface;
    bool gpu, baked;
    int grid[3];
    // S16: the last simulated frame's whitewater: where it was made and its time (ms, wall clock; on the GPU, the
    // copy of the result for the cache apart)
    bool ww_on_gpu;
    double ms_ww, ms_ww_read;
} LiquidStats;
bool liquid_stats(const struct Scene* s, int domain_object, LiquidStats* out);
// S28a: the liquid's level over a grid of columns of the ground plane (cells of `cell` m from lo, nx x ny): level[]
// (world z; the caller sets it to a very low number first) is raised to the highest liquid over each column: the
// particles of the newest cached frame at or up to 3 frames before the scene's (else what the domain shows: its points
// and its surface mesh). Returns the columns that have liquid.
int liquid_level_columns(const struct Scene* s, int domain_object, const float lo[2], float cell, int nx, int ny, float* level);
// S2: the last simulated frame's effectors taken as signed distance grids made on the GPU (sim_sdf.h): how many, the
// time of making them (wall clock, and on the GPU). False when the domain has no runtime.
bool liquid_sdf_stats(const struct Scene* s, int domain_object, int* count, double* wall_ms, double* gpu_ms);
// The display points of the domain at the shown frame: positions (3 floats), a 0..1 value for the colour (velocity,
// viscosity or age) and the whitewater (positions + type 0 spray, 1 foam, 2 bubble). Valid until the next evaluation.
typedef struct LiquidDisplayData {
    int count;
    const float* pos;
    const float* value;
    int ww_count;
    const float* ww_pos;
    const uint8_t* ww_type;
    float point_size;      // m
    float ww_size[3];      // m, by type
    uint8_t color_by, display;
    uint32_t serial;       // changes when the data changes (upload)
    vec3 lo, hi;           // the domain's box (world)
    mat4 xf;               // pos and ww_pos to world (the domain moved since the shown frame was simulated: a bake)
} LiquidDisplayData;
bool liquid_display(const struct Scene* s, int domain_object, LiquidDisplayData* out);
// A hash of the cached frame's data (surface, points, whitewater; 0 when not cached): tests of determinism.
uint64_t liquid_frame_hash(const struct Scene* s, int domain_object, int frame);
// The render (render.c): the whitewater of the shown frames appended to the particles' spheres.
struct ParticleSpheres;
bool liquid_render_spheres(struct Scene* s, struct ParticleSpheres* sp);

// --- GPU solver (liquid_gpu.c; the renderer or the tests hand one over) ---------------------------------------------------
typedef struct LiquidGpu LiquidGpu;
void liquid_set_gpu(LiquidGpu* gpu); // NULL: the CPU solver (the GPU state of the domains is dropped)
LiquidGpu* liquid_get_gpu(void);

// --- Cache and bake (also the SimType callbacks) ------------------------------------------------------------------------
// Simulates the domain up to frame (as playing), filling the cache; returns the frames simulated.
int liquid_simulate_to(struct Scene* s, int domain_object, int frame);
bool liquid_bake(struct Scene* s, int domain_object, int task_id, char* err, int cap);
void liquid_free_bake(struct Scene* s, int domain_object);
void liquid_reset(struct Scene* s, int domain_object); // -1: every domain
// The folder of a disk bake: cache_dir, or "<file>_liquid/<domain>" next to the .tlend (liquid_set_file_path).
void liquid_bake_dir(const struct Scene* s, int domain_object, char* out, int cap);
void liquid_set_file_path(const char* tlend_path);

// --- Export / import (liquid_io.c) -----------------------------------------------------------------------------------
// The particles (and whitewater) of the domain at frame as a PLY of points: x y z vx vy vz + type (0 liquid, 1 spray,
// 2 foam, 3 bubble), binary little endian. LiquiGen and Houdini read it.
bool liquid_export_points_ply(struct Scene* s, int domain_object, int frame, const char* path, bool whitewater, char* err, int cap);
// The surface level set (and velocity) of frame as OpenVDB (vdb.h) grids "surface" (level set) and "velocity".
bool liquid_export_vdb(struct Scene* s, int domain_object, int frame, const char* path, char* err, int cap);
// A sequence of frames ("liquid_####.ply"/".vdb", the frames of the cache range); task_id may be 0.
bool liquid_export_sequence(struct Scene* s, int domain_object, const char* first_path, int kind, int task_id, char* err, int cap);
enum { LIQ_EXPORT_PLY = 0, LIQ_EXPORT_VDB = 1, LIQ_EXPORT_PLY_WW = 2 };
// Points from a PLY (x y z, optional velocity): the particles of a new Geometry state of the domain at its start frame
// (LiquiGen / Houdini particle caches used as the initial liquid). Returns the count read, -1 on failure.
int liquid_import_points_ply(struct Scene* s, int domain_object, const char* path, char* err, int cap);
// A level set VDB ("surface", or the first float level set) as a mesh object (surface nets); returns the object or -1.
int liquid_import_vdb_mesh(struct Scene* s, const char* path, char* err, int cap);

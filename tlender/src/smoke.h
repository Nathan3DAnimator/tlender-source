// Fire, smoke and explosions: an Eulerian gas solver (smoke_solver.c on the CPU, smoke_gpu.c + shaders/smoke.comp on
// the GPU, the same steps) run by the smoke simulation (smoke_sim.c, a SimType of sim.h) on Volume objects whose source
// is a simulation (volume_object.h): the domain. Emitters and colliders are settings of any object (Object.smoke).
//
// The grid (both solvers): a MAC grid (velocity components on the cell faces, pressure and the scalars at the centers)
// over the domain object's box, in the box's own axes; the domain may be adaptive (the allocated box of cells follows
// the smoke inside the domain, in steps of 16 cells: memory and time only where something is). Each step:
//   1. advection of the velocity and of the scalars (density, temperature, fuel, flame) by MacCormack with clamping
//      (semi-Lagrangian or BFECC as options), RK2 backtrace;
//   2. emission (each emitter's influence voxelized on the CPU: meshes, shape primitives, particles, curves),
//      combustion (fuel burning above the ignition temperature into heat, flame, smoke and gas expansion), cooling and
//      dissipation;
//   3. forces: buoyancy (temperature up, smoke down), vorticity confinement, curl-noise turbulence masked by the smoke,
//      wind and the scene's force fields (physics.h, the same kernel the particles use), explosion pulses;
//   4. pressure projection by a multigrid V-cycle (red-black Gauss-Seidel, trilinear prolongation) with the expansion as
//      a divergence source, closed walls / colliders as Neumann faces, open borders as Dirichlet.
// Parameters follow EmberGen's (voxel_size, combustion_*, temperature_cooling, smoke_dissipation, vorticity_constant,
// noise_*), with Blender's units where Blender has the same thing (temperature 1 = 1000 K for the render).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;
struct Object;
struct PhysWorld;
struct VolumeGridSet;

typedef enum SmokeAdvection { SMOKE_ADV_SEMI_LAGRANGE = 0, SMOKE_ADV_MACCORMACK = 1, SMOKE_ADV_BFECC = 2 } SmokeAdvection;
typedef enum SmokeWall { SMOKE_WALL_XNEG = 1, SMOKE_WALL_XPOS = 2, SMOKE_WALL_YNEG = 4, SMOKE_WALL_YPOS = 8, SMOKE_WALL_ZNEG = 16, SMOKE_WALL_ZPOS = 32 } SmokeWall;
typedef enum SmokeDevice { SMOKE_DEVICE_AUTO = 0, SMOKE_DEVICE_CPU = 1, SMOKE_DEVICE_GPU = 2 } SmokeDevice;
// The look of the fire (the Fire/Explosion nodes' presets and the viewport's color ramp)
typedef enum SmokeFireColor {
    SMOKE_FIRE_NATURAL = 0, // blackbody of the flame temperature (wood, candle)
    SMOKE_FIRE_HOT = 1,     // whiter core (gas, jet)
    SMOKE_FIRE_EXPLOSION = 2, // dense orange with dark smoke
    SMOKE_FIRE_BLUE = 3,    // gas burner / magic
    SMOKE_FIRE_GREEN = 4,   // chemical / magic
    SMOKE_FIRE_PURPLE = 5,  // magic
    SMOKE_FIRE_COUNT
} SmokeFireColor;

// Domain settings (an OBJ_VOLUME whose source is a simulation).
typedef struct SmokeDomain {
    float voxel_size;       // m (EmberGen's voxel_size), 0.05
    int max_resolution;     // cells along the longest axis at most (caps voxel_size for big domains), 256
    bool adaptive;          // the allocated box follows the content (EmberGen's adaptive bounds, Blender's Adaptive Domain)
    int adapt_margin;       // cells kept around the content, 6
    float adapt_threshold;  // what counts as content (density + flame + fuel + |temperature|), 0.005
    uint8_t closed_walls;   // SmokeWall bits (Blender's border collisions; 0: all open)
    uint8_t device;         // SmokeDevice
    uint8_t advection;      // SmokeAdvection (MacCormack)
    bool half_velocity;     // GPU: velocity stored in 16 bits (EmberGen's default; off: 32 bits)
    float time_scale;       // 1
    int substeps;           // per frame, 1
    int pressure_iterations; // multigrid V-cycles per step, 1 (warm started: the last step's pressure)
    // Buoyancy and gravity (with the scene's gravity)
    float buoyancy_heat;    // Blender's beta (heat goes up), 1
    float buoyancy_density; // Blender's alpha (smoke goes down), 0
    float gravity_scale;    // EmberGen's overall_gravity, 1
    // Combustion (EmberGen's combustion_*)
    float ignition_temperature; // 0.6 (x1000 K): fuel burns above it
    float burn_rate;        // combustion_fuel_loss: fraction of the fuel burnt per second, 6
    float heat_release;     // combustion_temperature_gain: temperature per unit of fuel burnt, 2
    float flame_gain;       // combustion_flames_gain: flame per unit of fuel burnt, 6
    float smoke_gain;       // extinction_smoke_gain: smoke per unit of fuel burnt, 1
    float expansion;        // combustion_gas_release: divergence per unit of fuel burnt (explosions), 0.5
    // Decay
    float temperature_cooling; // per second, 1.2
    float smoke_dissipation;   // per second, 0.05
    float flame_dissipation;   // per second, 8
    float fuel_dissipation;    // per second, 0
    // Detail
    float vorticity;        // vorticity_constant (confinement), 0.4
    float noise_strength;   // curl noise turbulence (m/s^2), 0.8
    float noise_scale;      // m, 0.4
    float noise_speed;      // how fast the noise changes, 1
    int noise_octaves;      // 2
    float noise_mask;       // how much the smoke/heat gate the noise (0: everywhere), 1
    vec3 wind;              // constant wind (m/s^2 toward)
    float velocity_damping; // per second, 0
    // Directed simulation (S29; the GPU solver): the smoke is driven into the shape of an object, and held still
    char target_object[64];    // the shape's object by name ("": none)
    float target_strength;     // m/s: how fast the smoke outside the shape is carried to it, 1.5
    float target_stick;        // 0..1 of the velocity taken away per step inside the shape and at its surface, 0.9
                               // (below about 0.8 the flow inside carries smoke out and the advection, which does
                               // not keep the amount, makes more of it on the way back)
    int target_start, target_full, target_release; // frames: the weight grows 0 -> 1 from start to full; 0 from release on (0: never)
    int hold_frame;            // the velocity is held until this frame and let go at it (0: off)
    float hold_amount;         // 0..1 of the velocity taken away per frame while held, 1
    // Shaping (S9; both solvers), off by default. Disturbance: a small-scale random push that breaks up the smooth
    // surface of the gas without changing where it goes, kept to the front (the edge of the gas moving into clear
    // air: an explosion's shell) by disturbance_front. Shredding: a push along the heat gradient, toward the heat
    // where the gradient is sharp and away from it where it is soft, which pulls flames and hot smoke into streaks.
    float disturbance;         // m/s^2 (0: off)
    float disturbance_scale;   // m: the size of its blocks, 0.12
    float disturbance_front;   // 0..1: 0 wherever there is gas, 1 only at the front, 1
    float shredding;           // m/s^2 (0: off)
    // The look after the simulation (S9): applied to the grids the renders read, with no new simulation
    float look_density;        // gain of the density, 1
    float look_contrast;       // exponent of the density (1: none; above 1 thins the wisps and keeps the cores)
    float look_flame;          // gain of the flame, 1
    float look_erosion;        // 0..1: how much a noise eats of the density (the edges go first), 0
    float look_erosion_scale;  // m: the size of that noise, 0.25
    // Fire as a light source in the Real-Time engine (S11, fire_light.h): the volume's emission summed into point
    // lights that light the scene. Any Volume object (a simulation or a VDB file); no new simulation.
    float fire_light;          // the lights' gain (0: off; 1: what the volume emits)
    float fire_light_count;    // how many lights (1..FIRE_LIGHT_MAX), 4
    // Toon volume (S31): the smoke, the flame and the temperature in flat bands (cel shading of a volume). Part of the
    // look after the simulation: the renders' grids and the viewport, no new simulation.
    float look_toon;           // bands (0: off; 2..8)
    // Cache and bake
    int frame_start, frame_end;   // 1, 250
    int cache_budget_mb;          // memory for the real time cache of render data, 1024
    char bake_dir[260];           // "" = <file>_smoke/<object> (or the temp folder)
    bool bake_half;               // VDB in 16 bits
    // The look (viewport and the default material)
    uint8_t fire_color;           // SmokeFireColor
    float display_density;        // viewport density multiplier, 1
    float display_flame;          // viewport flame brightness, 1
    vec3 smoke_color;             // 0.6 gray
    // EmberGen's simple panel works on top of these through smoke_simple_* (no own fields)
} SmokeDomain;

typedef enum SmokeShape {
    SMOKE_SHAPE_MESH = 0,      // the object's (evaluated) mesh
    SMOKE_SHAPE_SPHERE = 1,    // unit primitives in the object's space (EmberGen's Node_Shape_Primitive), scaled by it
    SMOKE_SHAPE_BOX = 2,
    SMOKE_SHAPE_CYLINDER = 3,
    SMOKE_SHAPE_CONE = 4,
    SMOKE_SHAPE_TORUS = 5,
    SMOKE_SHAPE_CAPSULE = 6,
    SMOKE_SHAPE_PARTICLES = 7, // the object's particle systems (spheres of particle_radius)
    SMOKE_SHAPE_CURVE = 8,     // a curve object's spline (capsules along it)
    SMOKE_SHAPE_COUNT
} SmokeShape;

typedef enum SmokeEmitMode { SMOKE_EMIT_ADD = 0, SMOKE_EMIT_MAX = 1, SMOKE_EMIT_SET = 2 } SmokeEmitMode;

// An emitter (Blender's Fluid Flow, EmberGen's Node_Emitter) and/or a collider (Blender's Fluid Effector).
typedef struct SmokeObject {
    bool emit;               // the object emits into smoke domains
    bool collide;            // the object blocks the gas
    uint8_t shape;           // SmokeShape
    uint8_t mode;            // SmokeEmitMode (Add: rates per second; Max/Set: values)
    float density, temperature, fuel, flame; // what it emits (Add: per second): 1, 1, 0, 0
    float surface_thickness; // m: also emits in a band outside the surface (0: inside only; flat meshes need it), 0.05
    float velocity_normal;   // m/s along the surface normal (out of the shape)
    float velocity_factor;   // of the object's own motion, 1
    vec3 velocity;           // initial velocity (world), m/s
    float velocity_influence; // how much the emitted velocity replaces the gas velocity, 1
    float noise;             // random variation of the emission (0..1), 0
    float noise_scale;       // m, 0.2
    float expansion;         // divergence it injects (explosive bursts), 0
    // When: frames [frame_start, frame_end] (end < start: always), and bursts (EmberGen's burst_interval/duration)
    int frame_start, frame_end;
    float burst_interval;    // seconds between bursts (0: continuous)
    float burst_duration;    // seconds a burst lasts
    float particle_radius;   // m, for SMOKE_SHAPE_PARTICLES, 0.05
    float collider_friction; // 0..1 (0: free slip), 0
} SmokeObject;

void smoke_domain_defaults(SmokeDomain* d);
void smoke_object_defaults(SmokeObject* o);
// S29: the shape target's weight at a frame (0 without a target; the ramp start -> full, 0 from release on), and the
// part of the velocity a step takes away while the frame is held (substeps steps per frame).
float smoke_target_weight(const SmokeDomain* d, float frame);
float smoke_hold_step(const SmokeDomain* d, float frame, int substeps);
// The settings as "name=value;..." (files, presets, tests); unknown names are skipped.
int smoke_domain_params(const SmokeDomain* d, char* out, int cap);
// S9: the look after the simulation changes the grids (smoke_look_apply): false with the defaults (nothing to do).
bool smoke_look_active(const SmokeDomain* d);
// S31: a value in flat bands, as the toon look makes it (the viewport's shader does the same, volume_view.frag).
// Density (any positive value): banded over 1 - exp(-v), each band at its middle. Flame (0..1): each band at its middle.
float smoke_toon_density(float v, int bands);
float smoke_toon_unit(float v, int bands);
int smoke_toon_bands(const SmokeDomain* d); // 0 when off, else 2..8
struct VolumeGridSet;
// Applies the domain's look to a frame's grids ("density", "flame") in place; index_to_world places the erosion's noise.
void smoke_look_apply(const SmokeDomain* d, struct VolumeGridSet* set);
void smoke_domain_set_params(SmokeDomain* d, const char* list);
int smoke_object_params(const SmokeObject* o, char* out, int cap);
void smoke_object_set_params(SmokeObject* o, const char* list);
// Is the emitter on at this time (frames, bursts)?
float smoke_object_active(const SmokeObject* o, float frame, float fps);

// EmberGen's simple panel: five sliders over the settings (each 0..1, 0.5 = the defaults' look).
typedef struct SmokeSimple {
    float detail;     // voxel size (more detail = smaller voxels)
    float combustion; // burn rate, heat, expansion
    float turbulence; // vorticity and noise
    float dissipation; // smoke, heat and flame decay
} SmokeSimple;
void smoke_simple_get(const SmokeDomain* d, SmokeSimple* out);
void smoke_simple_set(SmokeDomain* d, const SmokeSimple* in, float domain_size);
// The color of the fire preset (SmokeFireColor) at flame x in 0..1, luminance about 1 (the viewport and the flipbooks; the
// render uses the Fire/Explosion nodes, the same colors).
void smoke_fire_ramp(int preset, float x, float out[3]);

// ----------------------------------------------------------------------------------------------------------------------
// The solver (CPU reference; smoke_gpu.h has the same steps on the GPU). Index space: cell (i, j, k) of the domain's
// virtual grid has its center at domain_lo + (i + 0.5) * h in the domain's frame.

typedef struct SmokeFrameEmitter SmokeFrameEmitter;

// One emitter or collider voxelized for a step: weights over a box of cells of the virtual grid.
struct SmokeFrameEmitter {
    int lo[3], dim[3];   // box of virtual cells
    float* weight;       // dim[0] * dim[1] * dim[2], 0..1 (x fastest)
    float* normal;       // 3 per cell (out of the shape), may be NULL
    bool collider;
    SmokeObject set;     // its settings (the rates, scaled by its activity this step)
    vec3 velocity;       // the object's velocity at the cell center: lin + ang x (p - c) (domain frame)
    vec3 lin_vel, ang_vel, center;
    float noise_seed;
    uint64_t data_key;   // nonzero: the identity of weight/normal (the same key = the same arrays' content; the GPU
                         // uploads them again only when a key changes). 0: unknown (uploaded every frame)
};

typedef struct SmokeStepInput {
    float dt;                // seconds of the step
    float time;              // seconds since the start (noise animation)
    vec3 gravity;            // domain frame, m/s^2
    vec3 wind;               // domain frame
    const SmokeFrameEmitter* emitters;
    int emitter_count;
    const struct PhysWorld* world; // physics.h: the scene's force fields (NULL: none)
    mat4 to_world;           // domain index space -> world (for the fields and the world-space noise)
    float target_weight;     // S29: 0..1 of the shape target at this step (smoke_target_weight)
    float hold;              // S29: 0..1 of the velocity taken away by this step ("hold the frame"; smoke_hold_step)
    mat4 world_dir_to_domain; // rotation of world directions into the domain frame
    mat4 domain_dir_to_world; // and back
} SmokeStepInput;

typedef struct SmokeGrid {
    int vres[3];             // virtual resolution (cells)
    float h;                 // voxel size (m)
    vec3 lo;                 // domain frame position of the virtual grid's corner
    int box_lo[3], n[3];     // the allocated box (virtual cells) and its size
    // MAC velocity packed: vel[(i + j * (n0 + 1) + k * (n0 + 1) * (n1 + 1)) * 3 + c] is component c on the face of
    // cell (i, j, k) toward -c (u at i - 1/2, v at j - 1/2, w at k - 1/2); i in [0, n0] etc.
    float* vel;
    float* scal;             // 4 per cell: density, temperature, fuel, flame
    float* q;                // pressure * dt (warm start)
    uint8_t* solid;          // per cell: 1 inside a collider
    float* solid_vel;        // 3 per cell
    float* div_src;          // expansion (1/s) per cell, this step
    float* tmp;              // scratch
    size_t tmp_cap;
    double residual;         // after the last projection: max |div u - S| * h / max(|u|, 1e-3) (relative)
    int steps;
} SmokeGrid;

bool smoke_grid_init(SmokeGrid* g, const int vres[3], float h, vec3 lo);
void smoke_grid_free(SmokeGrid* g);
bool smoke_grid_copy(SmokeGrid* dst, const SmokeGrid* src);
// Moves / resizes the allocated box (keeping what overlaps).
bool smoke_grid_resize(SmokeGrid* g, const int box_lo[3], const int n[3]);
// The box the content (+margin) and the emitters need, rounded to 16 cells, inside the virtual grid.
void smoke_grid_needed_box(const SmokeGrid* g, const SmokeFrameEmitter* em, int count, int margin, float threshold,
                           int lo[3], int n[3]);
// One step.
void smoke_grid_step(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in);
// The parts of a step (tests): advect, sources, forces, project.
void smoke_grid_advect(SmokeGrid* g, const SmokeDomain* d, float dt);
void smoke_grid_sources(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in);
void smoke_grid_forces(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in);
void smoke_grid_project(SmokeGrid* g, const SmokeDomain* d, float dt, int vcycles);
// max |div u - S| (1/s) over the fluid cells, and the max face speed
float smoke_grid_divergence(const SmokeGrid* g, float* max_speed);
float smoke_grid_total(const SmokeGrid* g, int channel); // sum of a scalar over the cells (times h^3)
// The render data as sparse grids: "density", "temperature", "flame", "fuel" (and "velocity" when with_velocity),
// active voxels where something is, index space of the virtual grid with to_world as the transform.
bool smoke_grid_to_volume(const SmokeGrid* g, mat4 index_to_world, bool with_velocity, struct VolumeGridSet* out);
bool smoke_emitter_moves(const SmokeFrameEmitter* em); // an emitter that sets the gas velocity

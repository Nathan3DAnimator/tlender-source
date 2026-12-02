// The settings of a Liquid modifier (Blender's Fluid modifier of type Liquid: the domain, the flows and the effectors;
// LiquiGen's Simulation, Emitter, Drain and Collider nodes). POD, kept in the modifier stack (modifier.h), so the undo,
// duplicate, remap and the .tlend modifier lines carry it as it is. The runtime (particles, grids, cache) lives in
// liquid.c, keyed by `uid`.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TL_LIQ_PATH_LEN 260

// The role of the object (Blender's FluidModifierData.type)
// S15: Ocean (ocean.h): the object's mesh becomes an FFT sea to the horizon (no simulation)
typedef enum LiquidRole { LIQ_DOMAIN = 0, LIQ_FLOW = 1, LIQ_EFFECTOR = 2, LIQ_OCEAN = 3, LIQ_ROLE_COUNT } LiquidRole;
// What a flow does (Blender's flow_behavior; LiquiGen's emission_mode Fill / Continuous_Generation and the Drain node)
typedef enum LiquidFlowBehavior { LIQ_FLOW_INFLOW = 0, LIQ_FLOW_OUTFLOW = 1, LIQ_FLOW_GEOMETRY = 2 } LiquidFlowBehavior;
// Where it emits (LiquiGen's emission_location; Blender's volume_density / surface_distance)
typedef enum LiquidFlowSource { LIQ_SOURCE_VOLUME = 0, LIQ_SOURCE_SURFACE = 1 } LiquidFlowSource;
// The surface's particle kernel (LiquiGen's meshing kernel; Yu & Turk's anisotropic kernels)
typedef enum LiquidMeshKernel { LIQ_KERNEL_ISOTROPIC = 0, LIQ_KERNEL_ANISOTROPIC = 1 } LiquidMeshKernel;
// The viewport display of the particles (also the colouring of the points)
typedef enum LiquidDisplay { LIQ_SHOW_MESH = 0, LIQ_SHOW_PARTICLES = 1, LIQ_SHOW_BOTH = 2 } LiquidDisplay;
typedef enum LiquidColorBy { LIQ_COLOR_VELOCITY = 0, LIQ_COLOR_VISCOSITY = 1, LIQ_COLOR_AGE = 2, LIQ_COLOR_PLAIN = 3 } LiquidColorBy;
// Domain borders that are walls (bits): -X +X -Y +Y -Z +Z (Blender's use_collision_border_*)
#define LIQ_BORDER_ALL 0x3F

typedef struct LiquidSettings {
    uint32_t uid;                 // runtime key (unique per modifier; duplicates get a new one)
    uint8_t role;                 // LiquidRole
    // --- Domain ------------------------------------------------------------------------------------------------
    int resolution;               // cells along the longest side of the domain (Blender's resolution_max, 64)
    float time_scale;             // 1
    float cfl;                    // particles move at most this many cells per substep (Blender's cfl_condition 4)
    int substeps_min, substeps_max; // 1, 8 (Blender's timesteps_min / max)
    float flip_ratio;             // 0.97: FLIP (1) / APIC (0) blend of the particle velocities
    int particles_per_axis;       // 2: 2x2x2 particles per filled cell (Blender's particle_number)
    float particle_radius;        // 1: the surface's particle radius in cells (Blender's particle_radius)
    uint8_t borders;              // walls of the domain (LIQ_BORDER_*), the others let the liquid out
    float viscosity;              // kinematic viscosity of the base liquid (m^2/s; water 1e-6)
    bool use_viscosity;           // the implicit viscosity solve (LiquiGen's viscosity_enabled)
    int viscosity_iterations;     // 30
    float surface_tension;        // N/m (water 0.072); 0 off
    float compression;            // divergence control: pushes crowded cells apart (0..1, 0.3)
    float decompression;          // pulls sparse cells together (0..1, 1: a disturbed pool keeps its volume)
    int pressure_iterations;      // CG iterations at most (60)
    float pressure_tolerance;     // relative residual (1e-4)
    bool use_gpu;                 // the GPU solver when there is one (else the CPU)
    // surface
    bool mesh_on;                 // the domain shows the liquid's surface (Blender's use_mesh)
    int mesh_scale;               // surface grid = sim grid times this (Blender's mesh_scale, 2)
    uint8_t mesh_kernel;          // LiquidMeshKernel
    float mesh_radius;            // particle radius for the surface, in sim cells (1; larger smooths more and inflates)
    int mesh_smooth;              // SDF smoothing passes (LiquiGen's smoothing_amount, 2)
    int mesh_smooth_vertices;     // mesh relaxation passes (Taubin, 6)
    float mesh_dilate;            // grows (+) or shrinks (-) the surface (cells of the surface grid)
    // whitewater (Ihmsen et al. 2012, as LiquiGen's Whitewater node and Mantaflow's secondary particles)
    bool ww_spray, ww_foam, ww_bubbles;
    float ww_trapped_air_min, ww_trapped_air_max; // potential range (Blender's sndparticle_potential_min/max_trappedair)
    float ww_wave_crest_min, ww_wave_crest_max;
    float ww_energy_min, ww_energy_max;
    float ww_trapped_air_rate, ww_wave_crest_rate; // particles per cell per second at the top of the range
    float ww_lifetime_min, ww_lifetime_max;        // seconds
    float ww_spray_drag, ww_bubble_buoyancy, ww_bubble_drag, ww_foam_decay;
    int ww_max;                   // whitewater particles at most (millions 2)
    bool ww_gpu;                  // S16: made on the GPU from the solver's particles there (off: read back, made on the CPU)
    int ww_material_slot;         // S16: the material slot the whitewater renders with (0: the first, the liquid's)
    bool tank_in_ocean;           // S15: a flattened tank in an ocean: the ocean around it leaves a hole and goes flat to its edges
    // display, cache
    uint8_t display;              // LiquidDisplay
    uint8_t color_by;             // LiquidColorBy
    int display_max;              // points drawn at most (1 M)
    int frame_start, frame_end;   // the cache range (1..250, as Blender's cache_frame_start/end)
    int cache_mb;                 // memory for the real time cache (frames of the surface + checkpoints, 2048)
    bool bake_to_disk;            // Bake writes the frames to cache_dir (else memory)
    char cache_dir[TL_LIQ_PATH_LEN]; // "" = "<file>_liquid/" next to the .tlend
    // --- Flow ----------------------------------------------------------------------------------------------------
    uint8_t flow_behavior;        // LiquidFlowBehavior (Geometry: fills once at the start frame)
    uint8_t flow_source;          // LiquidFlowSource
    bool flow_use;                // emits now (keyable as a property: Blender's use_flow)
    float surface_distance;       // emission thickness from the surface (m, 0 = volume only; Blender's 1.5 cells)
    bool use_initial_velocity;
    float initial_velocity[3];    // m/s, world
    float normal_factor;          // along the surface normal (m/s)
    float source_factor;          // the object's own motion added (Blender's velocity_factor, 1)
    float flow_viscosity;         // kinematic viscosity of this flow's particles (m^2/s, 0 = the domain's)
    float flow_lifetime;          // seconds the particles live (0 = forever; LiquiGen's lifetime_range)
    // --- Effector ------------------------------------------------------------------------------------------------
    bool effector_use;
    bool effector_invert;         // the liquid stays inside (a container's volume; LiquiGen's invert_shape)
    bool effector_planar;         // thin object: its surface within surface_thickness is solid (Blender's use_plane_init)
    float surface_thickness;      // m (0: one cell)
    float effector_friction;      // tangential velocity kept along the wall (0 slip .. 1 no slip; 0)
    bool effector_buoyancy;       // a rigid body: the liquid's pressure pushes it (two-way, a frame late)
    float effector_adhesion;      // 0..1: the liquid near it clings and slides off slowly; the object gets "wetness" where touched
    float effector_dry_time;      // seconds for its "wetness" to go from 1 to 0 once the liquid left (20)
    // --- Ocean (S15, ocean.h; written to the file only for the role) -----------------------------------------------------
    uint8_t ocean_spectrum;       // OceanSpectrum (Pierson-Moskowitz)
    int ocean_resolution;         // FFT samples per side of the tile (256)
    float ocean_size;             // the tile (m, 200): the waves repeat at this distance
    float ocean_wind;             // m/s (10)
    float ocean_direction;        // degrees: where the wind blows to (0: +X)
    float ocean_fetch;            // km of open water the wind blew over (JONSWAP, 100)
    float ocean_depth;            // m (200): shallow water slows the waves
    float ocean_choppiness;       // the horizontal displacement (sharp crests; 1)
    float ocean_amplitude;        // the heights times this (1)
    float ocean_small;            // waves shorter than this are damped (m, 0.3)
    float ocean_foam;             // foam where the surface folds (0..1, 1)
    float ocean_foam_coverage;    // more foam (0..1, 0.3)
    float ocean_radius;           // m to the horizon (5000)
    int ocean_rings, ocean_segments; // the polar grid (320 x 256)
    bool ocean_follow_camera;     // the grid's centre under the scene's camera (else the object's origin)
    int ocean_seed;
    float ocean_loop;             // s: the waves repeat in time (0: never)
    float ocean_wake;             // m: the height of the wake of the effectors at the sea's level (0.25; 0: none)
    float ocean_wake_time;        // s the wake lasts (12)
} LiquidSettings;

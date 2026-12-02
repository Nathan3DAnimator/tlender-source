// The settings of a Deformable Terrain modifier (granular.h): plain data kept in the modifier stack (modifier.h's
// union), so the undo, duplicating, copy and paste and the .tlend lines (modifier_params.c) carry them as they are.
#pragma once
#include <stdint.h>

// Material families (each one a constitutive model and its defaults: granular_settings_defaults)
typedef enum GranularMaterial {
    GRAN_SAND = 0,     // dry sand: Drucker-Prager, no cohesion
    GRAN_SAND_WET,     // wet sand: Drucker-Prager with cohesion
    GRAN_EARTH,        // soil / earth: Drucker-Prager, more cohesion and friction
    GRAN_MUD,          // mud: Bingham viscoplastic
    GRAN_SNOW,         // snow: elastoplastic with hardening (compacts)
    GRAN_GRAVEL,       // gravel: Drucker-Prager, steep, coarse
    GRAN_MATERIAL_COUNT
} GranularMaterial;

typedef enum GranularMode {
    GRAN_MODE_PARTICLES = 0, // MLS-MPM particles where something touches the terrain, the heightfield elsewhere
    GRAN_MODE_TRAILS = 1,    // the heightfield alone: trails, footprints and rims (cheap, like games' snow trails)
} GranularMode;

typedef enum GranularShow { GRAN_SHOW_LOOSE = 0, GRAN_SHOW_ALL = 1, GRAN_SHOW_NONE = 2 } GranularShow;
typedef enum GranularDevice { GRAN_DEVICE_AUTO = 0, GRAN_DEVICE_CPU = 1 } GranularDevice;

typedef struct GranularSettings {
    uint32_t uid;          // links the modifier to its runtime (cache); unique per terrain
    uint8_t material;      // GranularMaterial
    uint8_t mode;          // GranularMode
    uint8_t show;          // GranularShow: grains drawn (the terrain shows the bulk)
    uint8_t device;        // GranularDevice
    float cell;            // grid cell = terrain column (m); grains are half of it (8 per cell)
    float friction;        // internal friction angle (radians)
    float cohesion;        // 0..1
    float wetness;         // 0..1 (wet sand sticks, saturated slides; mud thins; snow packs)
    float stiffness;       // Young's modulus (Pa): stiffer = more substeps
    float density;         // kg/m^3
    float depth;           // depth of the layer that wakes up around what touches it (m)
    float max_depth;       // how far below the surface something can wake the material (m)
    float elasticity;      // trails: spring back of the pressed part, 0..1
    float compaction;      // trails: share of the pressed volume that compacts instead of going to the rim, 0..1
    float settle_speed;    // m/s: a woken region below it settles back into the heightfield
    float margin;          // m around the colliders where the material wakes up
    float grain_scale;     // drawn grain size (1: the spacing)
    float damping;         // velocity kept per second (1: none)
    int frame_start, frame_end;
    float cache_mb;        // memory of the real time cache
    float quality;         // substeps multiplier (1)
    float color[3];        // grains in the viewport
    float trail_range;     // the depth attribute's range (m): 0.5 = rest, 0 = this much lower, 1 = this much higher
    float adhesion;        // 0..1: the material clings to the colliders that go in and out of it (mud, wet earth) and drips off
    // (S4, 2026-10-27)
    float splash;          // 0..1: what an impact throws up (grains fly and fall back onto the ground), 0.5
    float splash_speed;    // m/s: impacts faster than this throw material, 1
    float spike_limit;     // m: the ground surface stops this far above its neighborhood (material hanging from what
                           // rises out of it, or flying, shows as grains instead of a stretched column); 0: no limit
} GranularSettings;

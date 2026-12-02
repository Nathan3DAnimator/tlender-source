// Voxel fluids: liquids and gases simulated block by block, Minecraft style. The domain is a box of blocks (its mesh
// becomes the blocks of each frame, cut as Minecraft draws water: sloped tops, the faces between blocks of the same
// fluid hidden); sources make or remove fluid where they are; obstacles and (on by default) every visible mesh inside
// the domain are solid blocks.
//
// Liquid, two rules:
//   Levels (Minecraft's water and lava): a source block never runs out; flowing blocks are one level weaker per block
//     away (gone after `liquid_reach` blocks), fall straight down and only spread sideways over something solid (or
//     from a source), heading for the nearest drop within `liquid_search` blocks; a block between two sources over the
//     ground becomes a source (infinite water).
//   Mass: each block holds an amount (1 = full) that falls, evens out with the blocks beside it and, squeezed, goes up:
//     the volume is kept (a tank fills level, the classic cellular water).
// Gas: a density per block (0..1) that rises (or sinks, heavy gas), evens out with the blocks around and fades; solid
//   blocks and liquid stop it, liquid entering a block pushes its gas up; it leaves by the open borders.
//
// Every update is an integer cellular automaton (the same result on any machine and order: deterministic), at a rate of
// its own (updates per second, Minecraft's water 4). The cache keeps every frame exactly (run-length coded), so any
// cached frame can be continued.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "voxel_fluid_settings.h"

struct Scene;

// --- settings -------------------------------------------------------------------------------------------------------
void vox_settings_defaults(VoxelFluidSettings* vs, int role);
uint32_t vox_new_uid(void);
const char* vox_role_name(int role); // msgid
// By name (the .tlend modifier line, the tests): false when the name is unknown.
bool vox_set_param(VoxelFluidSettings* vs, const char* name, const char* value);
int vox_params(const VoxelFluidSettings* vs, char* out, int cap);

// --- the solver (no scene: the tests use it directly) -------------------------------------------------------------------
#define VOX_ONE 4096            // a full block of liquid mass or of gas density
// The levels rule's block: 0 empty, else PRESENT with SOURCE, FALL or the distance from the source (1..7) in LEVEL
#define VOX_L_PRESENT 0x80
#define VOX_L_SOURCE 0x40
#define VOX_L_FALL 0x20
#define VOX_L_HELD 0x10         // a source held by a source object: no longer one when the object leaves the block
#define VOX_L_LEVEL 0x07
// What a source does to its blocks every update (VoxGrid.src)
#define VOX_SRC_LIQUID 1
#define VOX_SRC_GAS 2
#define VOX_SRC_DRAIN 4

typedef struct VoxGrid {
    int nx, ny, nz;
    uint8_t* solid;             // 1: a solid block
    uint8_t* lq;                // the levels rule (VOX_L_*)
    uint16_t* mass;             // the mass rule (VOX_ONE = a full block)
    uint16_t* gas;              // the gas density (VOX_ONE = full)
    uint8_t* src;               // the sources of this update (VOX_SRC_*), set by the caller
    uint8_t* src_gas;           // their gas density (0..255)
    // scratch
    int32_t* work;
    int32_t* work2;
    uint8_t* tmp8;
} VoxGrid;

// The rules of a domain for the solver (from its settings: vox_rules_from)
typedef struct VoxRules {
    uint8_t rule;               // VoxLiquidRule
    int reach, search;          // levels
    bool infinite;
    int flow;                   // mass: sideways share 0..256
    int buoyancy;               // gas: -256..256 of the density per update moved up (+) or down (-)
    int spread;                 // gas: 0..256
    int keep;                   // gas: kept per update (65536 = nothing lost)
    uint8_t borders;            // VOX_BORDER_* walls
} VoxRules;

void vox_rules_from(const VoxelFluidSettings* domain, VoxRules* r);
bool vox_grid_alloc(VoxGrid* g, int nx, int ny, int nz);
void vox_grid_free(VoxGrid* g);
void vox_grid_clear(VoxGrid* g);    // no fluid, no solid, no sources
static inline size_t vox_idx(const VoxGrid* g, int i, int j, int k) { return ((size_t)k * (size_t)g->ny + (size_t)j) * (size_t)g->nx + (size_t)i; }
// The sources of g->src: the liquid ones (and drains) before a liquid update, the gas ones (and drains) before a gas one
void vox_apply_liquid_sources(VoxGrid* g, const VoxRules* r);
void vox_apply_gas_sources(VoxGrid* g, const VoxRules* r);
// Solid blocks hold nothing (an obstacle moved in): their fluid goes
void vox_clear_solids(VoxGrid* g);
void vox_liquid_step(VoxGrid* g, const VoxRules* r); // one update of the liquid (then its gas pushed up)
void vox_gas_step(VoxGrid* g, const VoxRules* r);    // one update of the gas
// The liquid in a block (0 empty .. 1 full) as drawn: Minecraft's heights (a source 8/9, a flowing one less per level,
// a block with liquid above it 1)
float vox_liquid_height(const VoxGrid* g, const VoxRules* r, int i, int j, int k);
bool vox_has_liquid(const VoxGrid* g, const VoxRules* r, size_t idx);
// Totals: the liquid (blocks' heights, or the mass in blocks), the gas (density in blocks), the counts
typedef struct VoxTotals {
    double liquid, gas;
    int liquid_blocks, source_blocks, gas_blocks;
} VoxTotals;
void vox_totals(const VoxGrid* g, const VoxRules* r, float gas_threshold, VoxTotals* t);

// The blocks as quads (grid units: block (i, j, k) spans [i, i+1] x [j, j+1] x [k, k+1]); material 0 liquid, 1 gas;
// per vertex the density (the liquid's height, the gas's density) and a UV per face.
typedef struct VoxMesh {
    float* pos;                 // 3 per vertex (4 vertices per quad, in order)
    float* uv;                  // 2 per vertex
    float* dens;                // 1 per vertex
    uint8_t* mat;               // per quad
    int quads, cap;
} VoxMesh;
bool vox_build_mesh(const VoxGrid* g, const VoxRules* r, bool smooth_top, float gas_threshold, VoxMesh* out);
void vox_mesh_free(VoxMesh* m);

// --- the scene (the Voxel Fluid modifier: MOD_VOXEL_FLUID) -------------------------------------------------------------
int vox_modifier_of(const struct Scene* s, int object);             // its index in s->mods, -1
VoxelFluidSettings* vox_settings_of(struct Scene* s, int object);  // NULL when the object has none
int vox_add(struct Scene* s, int object, int role);                 // the modifier (or the one it has, set to role)
void vox_remove(struct Scene* s, int object);
int vox_domain_count(const struct Scene* s);
int vox_domain_object(const struct Scene* s, int idx);
bool vox_is_domain(const struct Scene* s, int object);
void vox_touch(struct Scene* s, int object);                        // a setting changed (the cache becomes outdated)
void vox_reset(struct Scene* s, int domain_object);                 // -1: every domain
int vox_simulate_to(struct Scene* s, int domain_object, int frame); // frames simulated
bool vox_bake(struct Scene* s, int domain_object, int task_id, char* err, int cap);
void vox_free_bake(struct Scene* s, int domain_object);
// The grid of the frame shown (NULL arrays when there is none); valid until the next evaluation.
bool vox_domain_grid(const struct Scene* s, int domain_object, const VoxGrid** g, VoxRules* r);

typedef struct VoxStats {
    int dims[3];
    float block;                // m (the block used: block_size or larger, by max_blocks)
    VoxTotals totals;
    int quads;
    int frames_cached;
    size_t memory;
    double ms_step, ms_mesh;
    bool baked;
} VoxStats;
bool vox_stats(const struct Scene* s, int domain_object, VoxStats* out);
void vox_sim_register(void);   // sim_registry.c

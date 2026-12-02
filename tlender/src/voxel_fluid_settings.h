// The settings of a Voxel Fluid modifier: liquids and gases simulated block by block, Minecraft style (voxel_fluid.h).
// POD, kept in the modifier stack (modifier.h) like the Liquid one, so undo, duplicate, remap and the .tlend modifier
// lines carry it as it is. The runtime (the blocks of each frame, the cache) lives in voxel_fluid.c, keyed by `uid`.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The role of the object: the domain (the block world where the fluid lives, its mesh becomes the blocks), a source
// (makes or removes fluid blocks where it is) or an obstacle (solid blocks; with "every mesh is solid" on the domain,
// every visible mesh inside it already is).
typedef enum VoxRole { VOX_DOMAIN = 0, VOX_SOURCE = 1, VOX_OBSTACLE = 2, VOX_ROLE_COUNT } VoxRole;
// What a source makes
typedef enum VoxSubstance { VOX_LIQUID = 0, VOX_GAS = 1 } VoxSubstance;
// How a source emits: source blocks that never run out (Minecraft's water source), a fill once at the start frame, or
// a drain (the blocks where it is empty every update, like a sponge)
typedef enum VoxEmitMode { VOX_EMIT_ALWAYS = 0, VOX_EMIT_ONCE = 1, VOX_EMIT_DRAIN = 2 } VoxEmitMode;
// The liquid's rule: Minecraft's levels (a source block, flowing blocks losing one level per block, at most `reach`
// blocks away, falling columns, infinite sources) or by mass (each block holds an amount that flows down and evens out
// sideways: the volume is kept and pools fill level)
typedef enum VoxLiquidRule { VOX_RULE_LEVELS = 0, VOX_RULE_MASS = 1 } VoxLiquidRule;
// Domain borders that are walls (bits): -X +X -Y +Y -Z +Z; the open ones let the fluid out (the gas escapes by the top)
#define VOX_BORDER_ALL 0x3F

typedef struct VoxelFluidSettings {
    uint32_t uid;                 // runtime key (unique per modifier; duplicates get a new one)
    uint8_t role;                 // VoxRole
    // --- Domain ------------------------------------------------------------------------------------------------
    float block_size;             // m: the side of a block (0.25)
    int max_blocks;               // blocks along the longest side at most (256): a smaller block_size is raised to it
    uint8_t borders;              // walls of the domain (VOX_BORDER_*): all but the top (the gas leaves by it)
    bool collide_all;             // every visible mesh inside the domain is solid blocks (Minecraft's world)
    // liquid
    uint8_t liquid_rule;          // VoxLiquidRule
    int liquid_reach;             // levels: blocks a flow goes from its source on flat ground (water 7, lava 3)
    int liquid_search;            // levels: blocks it looks around for the nearest drop (water 4, lava 2)
    float liquid_rate;            // updates per second (Minecraft's water: every 5 game ticks = 4; lava 2/3)
    bool infinite_sources;        // levels: a block between two sources over the ground becomes a source
    float liquid_flow;            // mass: how much of the difference flows sideways per update (0..1, 1)
    // gas
    float gas_rate;               // updates per second (10)
    float gas_buoyancy;           // -1..1 of a block per update: rises (> 0, smoke, steam) or sinks (< 0, a heavy gas)
    float gas_spread;             // 0..1: how fast it evens out with the blocks around (0.6)
    float gas_dissipation;        // fraction lost per second (0.05)
    // display
    bool smooth_top;              // the liquid's top corners follow the blocks around (sloped, Minecraft's water);
                                  // off: flat steps
    float gas_threshold;          // gas blocks shown from this density (0..1, 0.05)
    // cache
    int frame_start, frame_end;   // the cache range (1..250)
    // --- Source ------------------------------------------------------------------------------------------------
    uint8_t substance;            // VoxSubstance
    uint8_t emit_mode;            // VoxEmitMode
    bool emit_use;                // emits now
    float gas_amount;             // gas: the density it fills its blocks with (0..1, 1)
    // --- Obstacle ----------------------------------------------------------------------------------------------
    bool obstacle_use;            // solid now
} VoxelFluidSettings;

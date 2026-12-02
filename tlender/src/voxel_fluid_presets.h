// Ready-made voxel fluid scenes (voxel_fluid_presets.c): Add > Simulation > Voxels and Object > Quick Effects.
#pragma once
#include "math3d.h"

struct Scene;

typedef enum VoxelPreset {
    VXP_CASCADE = 0, VXP_POOL, VXP_LAVA, VXP_SMOKE, VXP_HEAVY_GAS, VXP_HOT_SPRING, VXP_INFINITE, VXP_COUNT
} VoxelPreset;

const char* vox_preset_name(int preset); // msgid
const char* vox_preset_tip(int preset);  // msgid
int vox_preset_icon(int preset);         // UiIcon
// Makes the preset's objects around `at` (the domain selected); returns the domain object, -1 without memory.
int vox_preset_build(struct Scene* s, int preset, vec3 at);
// The selected meshes become sources of liquid (or gas) blocks, a domain around them; returns it or -1 (none).
int vox_quick(struct Scene* s, int substance);

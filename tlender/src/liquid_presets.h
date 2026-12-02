// Ready-made liquid scenes (liquid_presets.c): Add > Simulation > Liquids and Object > Quick Effects > Quick Liquid.
#pragma once
#include "math3d.h"

struct Scene;

typedef enum LiquidPreset {
    LQP_DAM_BREAK = 0, LQP_DROPLET, LQP_BALL_SPLASH, LQP_WATERFALL, LQP_FOUNTAIN, LQP_HONEY, LQP_LAVA, LQP_MERCURY,
    LQP_TOOTHPASTE, LQP_GOO, LQP_POOL, LQP_BOAT_WAKE, LQP_CROSSING, LQP_WALL_SPLAT, LQP_CUBE_FILL, LQP_WAVES, LQP_FLOATING, LQP_COUNT
} LiquidPreset;

const char* liquid_preset_name(int preset); // msgid
const char* liquid_preset_tip(int preset);  // msgid
// Makes the preset's objects around `at` (the domain selected); returns the domain object, -1 without memory.
int liquid_preset_build(struct Scene* s, int preset, vec3 at);
// Blender's Quick Liquid: the selected meshes become Geometry flows, a domain around them; returns it or -1 (none).
int liquid_quick(struct Scene* s);
// S16: the foam shader of a domain: its first slot gets the water that turns to foam by the surface's "foam" attribute
// (material preset Water with Foam) and a new slot the foam (preset Foam), which the whitewater's spheres render with
// (ww_material_slot). Materials of those names are reused. Returns the foam material, -1 (not a domain, no memory).
int liquid_foam_shader(struct Scene* s, int domain_object);

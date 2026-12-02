// The light tree of the path tracers (kernel/kernel_lighttree.h): built from the scene's light records and powers.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RENDER_LIGHT_TREE_MIN 8 // fewer lights: picked by power (the tree costs more than it gains)

// Floats the tree of nlights lights takes (0: no tree, picking by power: fewer than 2 lights).
uint32_t render_light_tree_floats(int nlights);

// Writes the tree at f + tree_off from the light records at f + light_off (KL_SIZE each) and their powers (W; the
// distant ones' as the scene build gives them, over a cross-section of scene_r2); boxes: 6 floats per light (min, max),
// read for the triangle lights. Returns the tree's depth (0: nothing written).
int render_light_tree_build(float* f, uint32_t tree_off, uint32_t light_off, const float* power, int nlights,
                            float scene_r2, const float* boxes);

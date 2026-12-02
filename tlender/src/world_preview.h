// Material Preview's Scene World (world_preview.c): the scene's World as Material Preview's world model (StudioHdri).
#pragma once
#include <stdbool.h>

#include "scene.h"
#include "studiolight.h"

// The fit of the scene's World, recomputed when the World changes (main thread); NULL without memory.
const StudioHdri* world_preview_hdri(const Scene* s);
// The World itself at 512 x 256 (equirectangular, RGB, row 0 at -Z, u = 0.5 - atan2(y, x) / 2 pi like the kernel's):
// Material Preview's background and sharp reflections with Scene World (a sky's clouds and sun, which the fit
// smooths away). key changes with the World. NULL without memory.
const float* world_preview_sky_map(const Scene* s, uint64_t* key);
#define WORLD_PREVIEW_SKY_W 512
#define WORLD_PREVIEW_SKY_H 256
// The World over the fit's grid (world_preview_map_width x _height, RGB, row 0 at -Z) and the fit of such a map.
bool world_preview_eval_map(const Scene* s, float* rgb);
bool world_preview_fit_map(const float* rgb, StudioHdri* out);
int world_preview_map_width(void);
int world_preview_map_height(void);

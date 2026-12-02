// The shelf's previews of materials, smart materials and smart masks, at the level of Substance Painter's: the asset
// applied to a texture set of a preview shape (a sphere for materials; a rounded cube with a groove for smart materials
// and masks, its mesh maps baked once and shared, so generators wear the edges and dirty the groove), composited on the
// CPU and drawn by a small rasterizer: image-based lighting from a studio made by code (softboxes as spherical
// Gaussians over a dark gradient, studiolight.h's math, nothing from Adobe), split-sum specular so roughness and metal
// read in the reflections, the height as parallax and cavity occlusion, the AO channel, coat, sheen, transmission,
// emission, opacity, and an ACES tone curve with a little extra contrast. No path tracer and no noise.
// No GPU and no ImGui (also in the tests).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meshmaps.h"
#include "scene.h"
#include "texpaint.h"

#define TEXTHUMB_VERSION 3 // bump when the look changes: the built-in library's thumbnails are made again
#define TEXTHUMB_RES 512   // texels of the preview's texture set

typedef enum TexThumbShape { TEXTHUMB_SPHERE = 0, TEXTHUMB_CUBE, TEXTHUMB_SHAPE_COUNT } TexThumbShape;

typedef struct TexThumb {
    Scene scene;
    int object;
    TexProject* project;
    TexSet* set;
    TexThumbShape shape;
    bool composited;
    TexImage ch[TCH_COUNT]; // the composite (data NULL: constant, chc)
    float chc[TCH_COUNT][3];
    TexImage cavity;        // occlusion from the height (1 channel), NULL data: none
    float h_mean;           // the height's average (the parallax's reference plane)
    double composite_ms, render_ms;
} TexThumb;

// The shape for a library asset type (TexAssetType).
TexThumbShape texthumb_shape_for(int tex_asset_type);
// Main thread: the scene with the shape and a project of res texels (template "full"); the cube's shared mesh maps are
// baked on the first call. The caller applies the asset to th->set. False with err.
bool texthumb_begin(TexThumb* th, TexThumbShape shape, int res, char* err, size_t err_cap);
// Whether the set reads images (the image cache is the main thread's: composite there).
bool texthumb_reads_images(const TexThumb* th);
// The channels' composites into th (any thread, while nothing else touches th). Done by texthumb_render if not yet.
bool texthumb_composite(TexThumb* th);
// Renders size x size RGBA, top row first, opaque (any thread, as texthumb_composite).
bool texthumb_render(TexThumb* th, int size, uint8_t* rgba);
void texthumb_end(TexThumb* th);
// The shared mesh maps of the cube (with texlib_shutdown / at exit).
void texthumb_shutdown(void);

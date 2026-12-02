// Deep EXR (plan item P5): an OpenEXR 2 "deepscanline" file with several samples per pixel, each with its depth (Z),
// its alpha and its premultiplied color, so that a compositor can merge the render with other deep images by depth
// and hold objects out without a matte for each.
//   - the samples come from the scene's geometry through the render's camera (rays over the rendered meshes, like
//     cryptomatte.h): one sample per object a pixel sees, at its nearest depth, with the part of the pixel it covers;
//   - the color of a pixel is the render's own, shared among its samples by their coverage: flattening the deep image
//     (front to back, "over") gives back the render exactly. A pixel that sees no mesh keeps one sample at the far
//     depth with its color (the World, a volume);
//   - not yet: a color of its own per sample (each object's own radiance), volumes as many samples (S37), depth of
//     field and motion blur.
// The writer and the reader here follow the OpenEXR file layout document (deep scan line parts, ZIPS or no compression).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "render.h"

#define DEEP_FAR 1e10f // the depth of the sample of a pixel that sees no mesh

typedef struct DeepImage {
    int w, h;
    uint32_t* offset; // w * h + 1: the first sample of each pixel (top row first); offset[w * h] = total
    uint32_t total;
    float* z;         // per sample: camera Z distance, nearest first within a pixel
    float* a;         // per sample: its alpha (what it hides of the samples behind it)
    float* rgb;       // per sample * 3: premultiplied color (NULL until deep_shade)
} DeepImage;

struct Scene;

// The geometry's samples: per pixel, each object's coverage (aa x aa rays where a pixel sees more than one thing) at its
// nearest depth. cancel may be NULL.
bool deep_from_scene(const struct Scene* s, const RenderCamera* cam, int aa, volatile int* cancel, DeepImage* out);
// Gives the samples the render's color and alpha (rgb: w * h * 3 premultiplied scene linear, top row first; alpha: w * h
// or NULL = opaque): the alphas become "over" alphas and a pixel's samples flatten to its render color.
bool deep_shade(DeepImage* d, const float* rgb, const float* alpha);
void deep_free(DeepImage* d);
// Flattens the samples (front to back) into w * h * 4 premultiplied RGBA.
void deep_flatten(const DeepImage* d, float* rgba);

// The file: channels A, B, G, R (half floats, or 32-bit with full) and Z (32-bit float), ZIPS compression.
bool deep_exr_write(const char* path_utf8, const DeepImage* d, bool full_float, char* err, size_t err_cap);
// Reads a file written by deep_exr_write (the tests' reader: single part, deepscanline, ZIPS or none).
bool deep_exr_read(const char* path_utf8, DeepImage* out, char* err, size_t err_cap);

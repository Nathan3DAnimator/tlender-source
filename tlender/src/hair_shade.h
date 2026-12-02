// Per-strand shading of hair (Hair.mat_mode): the material of the surface face under each root and the surface's color
// there. The color is the surface material's color input (Principled's Base Color, a Diffuse's Color...: the first
// shader through Mix / Add Shader) evaluated at the root's UV by the shading kernel on the CPU, so image textures and
// procedurals count; constant colors cost nothing. The render (hair_render.c) puts them in the strands' info records
// (Hair Info's Surface Color, the "surface color" material mode) and the viewport draws them (cached in the runtime).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "hair.h"

struct Scene;

typedef struct HairShade {
    uint32_t count;  // strands
    int* mat;        // per strand: the scene material of its root's face on the surface (-1: none)
    float* color;    // per strand: rgb, the surface's color at the root (NULL when not asked for)
    uint64_t key;    // what it was made from (hair_shade_viewport)
} HairShade;

// Made for the strands of `roots` (hair_strand_roots). colors: also the surface colors. False without memory.
bool hair_shade_build(const struct Scene* s, const Hair* h, const HairRoots* roots, bool colors, HairShade* out);
void hair_shade_clear(HairShade* sh);
void hair_shade_free(HairShade* sh); // the struct too (the runtime's)

// The viewport's per-strand colors (every child, in the children's order; the display fraction draws a prefix), cached
// in the hair's runtime: the surface color (mode surface color), the face material's viewport color (mode surface).
// Mode own: own_mat (the hair's own material, for the textured views: Material Preview, Solid > Texture) evaluated at
// each root's UV like the surface colors (its color input: image textures and procedurals count, as in the render);
// NULL with own_mat -1 (one color for the whole hair).
const HairShade* hair_shade_viewport(const struct Scene* s, Hair* h, int own_mat);

// The surface colors at points of a mesh object's rest triangles (tri, barycentric weights of corners 1 and 2), the
// material of each point given (-1: the object's color): rgb per point. False without memory.
bool hair_surface_colors(const struct Scene* s, int object, uint32_t n, const uint32_t* tri, const float (*bary)[2],
                         const int* mat, float* rgb);

// Tests: the directional albedo of one hair closure for a view direction (wo, in a frame whose x is the fiber's
// tangent), by Monte Carlo over the sphere of light directions (n samples): the mean of BSDF * cos / pdf both for
// uniform directions (eval) and for the closure's own sampling (sample, Huang's weights included). model: 0 Chiang,
// 1 Huang, 2 Hair BSDF reflection, 3 transmission, 4 Toon. color: the Direct Coloring color (Toon: the base). h: the
// offset across the fiber -1..1. False when the inputs give no lobe. nonfinite: values that weren't finite.
typedef struct HairBsdfTest {
    int model;
    float color[3];
    float roughness, radial, coat, offset, ior, aspect;
    float h;
    float lobes[3]; // Huang's R, TT, TRT (0 0 0: all 1)
} HairBsdfTest;
bool hair_bsdf_albedo(const HairBsdfTest* t, vec3 wo, int n, float eval_rgb[3], float sample_rgb[3], int* nonfinite);

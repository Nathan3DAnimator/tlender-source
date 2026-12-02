// Blender's new hair (a Curves object) with its procedural hair node groups, curve by curve (hair_bnodes.c): a hair
// imported from a Curves object whose modifier is "Interpolate Hair Curves" or "Generate Hair Curves" keeps the
// group's inputs (HairBNodes) and its strands are made as the group makes them: Distribute Points on Faces (Random:
// per corner triangle, its own random numbers; Poisson Disk: the densest sampling thinned by distance and by the
// density mask), the guide nearest each root's nearest point copied, the others by Interpolate Curves (the nearest
// guides of the same mesh island weighted (dmax - d) / d, their shapes sampled by length and turned from the guide's up
// to the point's). Measured against Blender's evaluated curves (tools/curves_hair_ref.py, `tlender_tests curves-hair`).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "mesh.h"

struct Hair;
struct HairPsysStrands;

enum { HBN_INTERPOLATE = 0, HBN_GENERATE = 1 };

typedef struct HairBNodes {
    int kind;                 // HBN_*
    bool poisson;             // Distribution Method: Poisson Disk (else Random)
    float density;            // per m^2 of the surface (in its own space)
    float density_mask;       // Density Mask when it is a value (1)
    char mask_attr[64];       // Density Mask read from this surface attribute or vertex group ("" none)
    float viewport_amount;    // the viewport's share of the density (the render uses 1)
    int seed;
    int guides_k;             // Interpolation Guides (4)
    bool part_islands;        // Part by Mesh Islands (true)
    bool follow_normal;       // Follow Surface Normal (false)
    float distance_to_guides; // keep only the points this near a guide root (0: all)
    float hair_length;        // Generate Hair Curves: Hair Length
    int control_points;       // and Control Points
    float to_surface[16];     // the hair object's space to the surface's (Blender works in the hair object's numbers)
    bool surface_relative;    // the surface brought into the hair object's space (5.3's groups: Object Info Relative);
                              // before, its own numbers are used as they are (Object Info Original)
    uint32_t guide_count;     // the guides it was made with (valid while equal)
} HairBNodes;

HairBNodes* hair_bnodes_new(void);
HairBNodes* hair_bnodes_copy(const HairBNodes* b);
void hair_bnodes_free(HairBNodes* b);
// The strands (render: the whole density; else the viewport amount), in the surface's space at rest.
bool hair_bnodes_build(const HairBNodes* b, const struct Hair* h, const Mesh* m, bool render, struct HairPsysStrands* out);
void hair_bnodes_write_text(FILE* f, const HairBNodes* b);
HairBNodes* hair_bnodes_read_text(const char* line); // the one `hbnodes` line

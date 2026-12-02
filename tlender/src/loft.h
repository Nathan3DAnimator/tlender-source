// Loft (plan item I28; Cinema 4D's Loft): a surface through a series of curves, the sections. Each section is taken
// as points evenly spaced along it; between sections the surface passes smoothly through every one of them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

typedef struct LoftSettings {
    int u_points;   // points taken along each section (32; 3..1024)
    int v_subdiv;   // rows added between two sections (4; 0..64)
    bool smooth;    // the surface passes through the sections in a smooth curve (else straight between them)
    bool closed;    // the last section is joined back to the first (a ring of sections)
    bool caps;      // closed sections get a face at the first and at the last one
} LoftSettings;

void loft_defaults(LoftSettings* ls);
// sections[i]: counts[i] points of section i, in the space of the new mesh; cyclic[i]: the section is a closed curve
// (its first point is not repeated at the end). The sections are taken as open ones unless every one is closed.
// out: a new mesh (rebuilt). False with fewer than 2 sections, a section with fewer than 2 points, or without memory.
bool loft_mesh(const vec3* const* sections, const uint32_t* counts, const bool* cyclic, int n, const LoftSettings* ls, Mesh* out);

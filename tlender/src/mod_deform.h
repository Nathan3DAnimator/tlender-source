// What the studio deformers (plan item I21: mod_nonlinear.c, mod_cluster.c, mod_deltamush.c, mod_wire.c,
// mod_proxwrap.c) share: the weight of a vertex (the modifier's vertex group), the falloff curves and the vertex
// adjacency of a mesh.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"
#include "modifier.h"

// The modifier's vertex group in the mesh: -1 when no group is set; -2 when one is set and the mesh doesn't have it
// (the modifier then moves nothing, as the other deformers of the stack).
int dfm_group(const Mesh* in, const char* vgroup);
// The weight of vertex v: 1 without a group (g < 0), else the group's weight, inverted when asked.
static inline float dfm_weight(const Mesh* in, int g, bool invert, uint32_t v) {
    if (g < 0) return 1.0f;
    float w = in->vgroups[g].w ? in->vgroups[g].w[v] : 0.0f;
    return invert ? 1.0f - w : w;
}
// The strength at x = distance / radius: 1 at 0, 0 from 1 on, by the DeformFalloff curve (mod_cluster.c).
float dfm_falloff(int curve, float x);

// The neighbors of each vertex by the mesh's edges (the faces' and the loose ones): those of v are
// nbr[start[v] .. start[v + 1]), in the order of the edges. mod_deltamush.c.
typedef struct DfmAdjacency {
    uint32_t* start; // [vert_count + 1]
    uint32_t* nbr;
    uint32_t vert_count;
} DfmAdjacency;
bool dfm_adjacency(const Mesh* m, DfmAdjacency* a); // false without memory (a empty)
void dfm_adjacency_free(DfmAdjacency* a);
// Laplacian smoothing in place: `iterations` passes, each moving every vertex towards the average of its neighbors by
// `amount` (0..1). tmp: vert_count entries of scratch. pin: per vertex, not zero keeps it (NULL: none).
void dfm_smooth(const DfmAdjacency* a, vec3* co, vec3* tmp, int iterations, float amount, const uint8_t* pin);

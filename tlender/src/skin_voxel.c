// Geodesic Voxel Bind (skin_layers.h; plan item I19). After Dionne and de Lasa, "Geodesic Voxel Binding for
// Production Character Meshes" (2013): the mesh is made solid in a voxel grid, the distance from each bone runs
// through the solid voxels only, and a vertex's weight for a bone falls with that distance. A bone therefore does not
// reach a surface it only sees across empty space (the other leg, an arm resting on the body).
#include "skin_layers.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

enum { VOX_EMPTY = 0, VOX_SURFACE = 1, VOX_INSIDE = 2, VOX_OUTSIDE = 3 };

typedef struct VoxGrid {
    vec3 lo;
    float cell;
    int n[3];
    size_t count;
    uint8_t* kind;
} VoxGrid;

static size_t vox_index(const VoxGrid* g, int x, int y, int z) { return ((size_t)z * (size_t)g->n[1] + (size_t)y) * (size_t)g->n[0] + (size_t)x; }

static bool vox_of(const VoxGrid* g, vec3 p, int c[3]) {
    c[0] = (int)floorf((p.x - g->lo.x) / g->cell);
    c[1] = (int)floorf((p.y - g->lo.y) / g->cell);
    c[2] = (int)floorf((p.z - g->lo.z) / g->cell);
    return c[0] >= 0 && c[1] >= 0 && c[2] >= 0 && c[0] < g->n[0] && c[1] < g->n[1] && c[2] < g->n[2];
}

// The voxels a triangle touches: points of the triangle no farther apart than half a voxel
static void vox_triangle(VoxGrid* g, vec3 a, vec3 b, vec3 c) {
    float l = fmaxf(v3_len(v3_sub(b, a)), fmaxf(v3_len(v3_sub(c, a)), v3_len(v3_sub(c, b))));
    int n = (int)ceilf(l / (g->cell * 0.5f)) + 1;
    if (n > 4096) n = 4096;
    for (int i = 0; i <= n; i++)
        for (int j = 0; j <= n - i; j++) {
            float u = (float)i / (float)n, v = (float)j / (float)n;
            vec3 p = v3_add(a, v3_add(v3_scale(v3_sub(b, a), u), v3_scale(v3_sub(c, a), v)));
            int q[3];
            if (vox_of(g, p, q)) g->kind[vox_index(g, q[0], q[1], q[2])] = VOX_SURFACE;
        }
}

// Everything the outside cannot reach without crossing the surface is inside
static bool vox_fill(VoxGrid* g) {
    uint32_t* stack = malloc(sizeof *stack * (g->count ? g->count : 1));
    if (!stack) return false;
    size_t top = 0;
    for (int z = 0; z < g->n[2]; z++)
        for (int y = 0; y < g->n[1]; y++)
            for (int x = 0; x < g->n[0]; x++) {
                if (x && y && z && x < g->n[0] - 1 && y < g->n[1] - 1 && z < g->n[2] - 1) continue;
                size_t i = vox_index(g, x, y, z);
                if (g->kind[i] == VOX_EMPTY) g->kind[i] = VOX_OUTSIDE, stack[top++] = (uint32_t)i;
            }
    static const int d6[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    while (top) {
        size_t i = stack[--top];
        int x = (int)(i % (size_t)g->n[0]), y = (int)((i / (size_t)g->n[0]) % (size_t)g->n[1]), z = (int)(i / ((size_t)g->n[0] * (size_t)g->n[1]));
        for (int k = 0; k < 6; k++) {
            int X = x + d6[k][0], Y = y + d6[k][1], Z = z + d6[k][2];
            if (X < 0 || Y < 0 || Z < 0 || X >= g->n[0] || Y >= g->n[1] || Z >= g->n[2]) continue;
            size_t j = vox_index(g, X, Y, Z);
            if (g->kind[j] == VOX_EMPTY) g->kind[j] = VOX_OUTSIDE, stack[top++] = (uint32_t)j;
        }
    }
    free(stack);
    for (size_t i = 0; i < g->count; i++)
        if (g->kind[i] == VOX_EMPTY) g->kind[i] = VOX_INSIDE;
    return true;
}

static bool vox_solid(const VoxGrid* g, size_t i) { return g->kind[i] == VOX_SURFACE || g->kind[i] == VOX_INSIDE; }

// Binary heap of (distance, voxel)
typedef struct HeapItem {
    float d;
    uint32_t v;
} HeapItem;
typedef struct Heap {
    HeapItem* a;
    size_t n, cap;
} Heap;

static bool heap_push(Heap* h, float d, uint32_t v) {
    if (h->n == h->cap) {
        size_t cap = h->cap ? h->cap * 2 : 1024;
        HeapItem* a = realloc(h->a, sizeof *a * cap);
        if (!a) return false;
        h->a = a, h->cap = cap;
    }
    size_t i = h->n++;
    while (i) {
        size_t p = (i - 1) / 2;
        if (h->a[p].d <= d) break;
        h->a[i] = h->a[p];
        i = p;
    }
    h->a[i].d = d, h->a[i].v = v;
    return true;
}

static HeapItem heap_pop(Heap* h) {
    HeapItem top = h->a[0], last = h->a[--h->n];
    size_t i = 0;
    for (;;) {
        size_t c = i * 2 + 1;
        if (c >= h->n) break;
        if (c + 1 < h->n && h->a[c + 1].d < h->a[c].d) c++;
        if (h->a[c].d >= last.d) break;
        h->a[i] = h->a[c];
        i = c;
    }
    if (h->n) h->a[i] = last;
    return top;
}

// Distances (in voxels) from a bone's segment through the solid voxels. Samples of the segment in a solid voxel start
// at 0; a bone wholly outside the solid starts at the solid voxel closest to it, at the gap's length.
static bool bone_field(const VoxGrid* g, vec3 head, vec3 tail, float* dist, Heap* h) {
    for (size_t i = 0; i < g->count; i++) dist[i] = INFINITY;
    h->n = 0;
    float len = v3_len(v3_sub(tail, head));
    int n = (int)ceilf(len / (g->cell * 0.5f)) + 1;
    bool any = false;
    for (int i = 0; i <= n; i++) {
        vec3 p = v3_add(head, v3_scale(v3_sub(tail, head), (float)i / (float)n));
        int c[3];
        if (!vox_of(g, p, c)) continue;
        size_t vi = vox_index(g, c[0], c[1], c[2]);
        if (!vox_solid(g, vi) || dist[vi] == 0.0f) continue;
        dist[vi] = 0.0f;
        if (!heap_push(h, 0.0f, (uint32_t)vi)) return false;
        any = true;
    }
    if (!any) { // the closest solid voxel to the segment
        float best = INFINITY;
        size_t bi = 0;
        vec3 d = v3_sub(tail, head);
        float dd = v3_dot(d, d);
        for (int z = 0; z < g->n[2]; z++)
            for (int y = 0; y < g->n[1]; y++)
                for (int x = 0; x < g->n[0]; x++) {
                    size_t vi = vox_index(g, x, y, z);
                    if (!vox_solid(g, vi)) continue;
                    vec3 c = v3(g->lo.x + ((float)x + 0.5f) * g->cell, g->lo.y + ((float)y + 0.5f) * g->cell, g->lo.z + ((float)z + 0.5f) * g->cell);
                    float t = dd > 0.0f ? clampf(v3_dot(v3_sub(c, head), d) / dd, 0.0f, 1.0f) : 0.0f;
                    float e = v3_len(v3_sub(c, v3_add(head, v3_scale(d, t))));
                    if (e < best) best = e, bi = vi;
                }
        if (best == INFINITY) return true; // no solid voxel at all
        dist[bi] = best / g->cell;
        if (!heap_push(h, dist[bi], (uint32_t)bi)) return false;
    }
    size_t nx = (size_t)g->n[0], nxy = nx * (size_t)g->n[1];
    while (h->n) {
        HeapItem it = heap_pop(h);
        if (it.d > dist[it.v]) continue;
        int x = (int)(it.v % nx), y = (int)((it.v / nx) % (size_t)g->n[1]), z = (int)(it.v / nxy);
        for (int dz = -1; dz <= 1; dz++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    if (!dx && !dy && !dz) continue;
                    int X = x + dx, Y = y + dy, Z = z + dz;
                    if (X < 0 || Y < 0 || Z < 0 || X >= g->n[0] || Y >= g->n[1] || Z >= g->n[2]) continue;
                    size_t j = vox_index(g, X, Y, Z);
                    if (!vox_solid(g, j)) continue;
                    // a diagonal step must not cut a corner through empty space
                    if ((dx != 0) + (dy != 0) + (dz != 0) > 1) {
                        if (dx && !vox_solid(g, vox_index(g, X, y, z))) continue;
                        if (dy && !vox_solid(g, vox_index(g, x, Y, z))) continue;
                        if (dz && !vox_solid(g, vox_index(g, x, y, Z))) continue;
                    }
                    float nd = it.d + sqrtf((float)(dx * dx + dy * dy + dz * dz));
                    if (nd < dist[j]) {
                        dist[j] = nd;
                        if (!heap_push(h, nd, (uint32_t)j)) return false;
                    }
                }
    }
    return true;
}

int skin_voxel_bind(const Armature* a, mat4 rel, Mesh* m, int resolution, float falloff, int max_influences, SkinVoxelStats* stats) {
    double t0 = tl_time_seconds();
    if (stats) memset(stats, 0, sizeof *stats);
    if (!m->vert_count || !m->face_count) return 0;
    if (resolution < 16) resolution = 16;
    if (resolution > 256) resolution = 256;
    falloff = clampf(falloff, 0.0f, 1.0f);
    if (max_influences < 1) max_influences = 1;
    int nb = 0;
    int* bones = malloc(sizeof *bones * (size_t)(a->bone_count ? a->bone_count : 1));
    if (!bones) return 0;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].deform) bones[nb++] = b;
    if (!nb) {
        free(bones);
        return 0;
    }
    if (max_influences > nb) max_influences = nb;
    VoxGrid g;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        lo.x = fminf(lo.x, p.x), lo.y = fminf(lo.y, p.y), lo.z = fminf(lo.z, p.z);
        hi.x = fmaxf(hi.x, p.x), hi.y = fmaxf(hi.y, p.y), hi.z = fmaxf(hi.z, p.z);
    }
    float ext = fmaxf(hi.x - lo.x, fmaxf(hi.y - lo.y, hi.z - lo.z));
    if (ext <= 0.0f) {
        free(bones);
        return 0;
    }
    g.cell = ext / (float)resolution;
    g.lo = v3(lo.x - 1.5f * g.cell, lo.y - 1.5f * g.cell, lo.z - 1.5f * g.cell); // a layer of outside all around
    g.n[0] = (int)ceilf((hi.x - lo.x) / g.cell) + 3;
    g.n[1] = (int)ceilf((hi.y - lo.y) / g.cell) + 3;
    g.n[2] = (int)ceilf((hi.z - lo.z) / g.cell) + 3;
    g.count = (size_t)g.n[0] * (size_t)g.n[1] * (size_t)g.n[2];
    g.kind = calloc(g.count, 1);
    float* dist = malloc(sizeof *dist * g.count);
    // per vertex: the bone distances of its voxel, for the max_influences closest
    float* vd = malloc(sizeof *vd * (size_t)m->vert_count * (size_t)nb);
    Heap heap = { 0 };
    int touched = 0;
    if (g.kind && dist && vd) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            const uint32_t* l = m->loops + m->face_start[f];
            for (uint32_t k = 2; k < m->face_size[f]; k++) vox_triangle(&g, m->co[l[0]], m->co[l[k - 1]], m->co[l[k]]);
        }
        bool ok = vox_fill(&g);
        uint32_t solid = 0;
        for (size_t i = 0; i < g.count; i++) solid += vox_solid(&g, i) ? 1 : 0;
        size_t* vvox = malloc(sizeof *vvox * m->vert_count);
        ok = ok && vvox;
        for (uint32_t v = 0; ok && v < m->vert_count; v++) {
            int c[3];
            vox_of(&g, m->co[v], c);
            for (int k = 0; k < 3; k++) c[k] = c[k] < 0 ? 0 : c[k] >= g.n[k] ? g.n[k] - 1 : c[k];
            vvox[v] = vox_index(&g, c[0], c[1], c[2]);
        }
        for (int i = 0; ok && i < nb; i++) {
            const Bone* b = &a->bones[bones[i]];
            vec3 head = mat4_mul_point(rel, b->head), tail = mat4_mul_point(rel, b->tail);
            ok = bone_field(&g, head, tail, dist, &heap);
            for (uint32_t v = 0; ok && v < m->vert_count; v++) {
                float d = dist[vvox[v]];
                if (d != INFINITY) { // inside the voxel: the straight distance from the vertex to the voxel's centre is below one voxel
                    d += 0.5f;
                }
                vd[(size_t)v * (size_t)nb + (size_t)i] = d;
            }
        }
        if (ok) {
            int* gi = malloc(sizeof *gi * (size_t)nb);
            float* w = malloc(sizeof *w * (size_t)nb);
            int* pick = malloc(sizeof *pick * (size_t)max_influences);
            if (gi && w && pick) {
                int keep = m->vgroup_active;
                bool had = m->vgroup_count > 0;
                for (int i = 0; i < nb; i++) {
                    gi[i] = mesh_vgroup_find(m, a->bones[bones[i]].name);
                    if (gi[i] < 0) gi[i] = mesh_vgroup_add(m, a->bones[bones[i]].name);
                    if (gi[i] >= 0) touched++;
                }
                if (had) m->vgroup_active = keep;
                uint32_t unreached = 0;
                float norm = 1.0f / (float)resolution; // distances as a fraction of the mesh's longest side
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    const float* d = vd + (size_t)v * (size_t)nb;
                    bool any = false;
                    for (int i = 0; i < nb; i++) {
                        if (d[i] == INFINITY) {
                            w[i] = 0.0f;
                            continue;
                        }
                        float x = d[i] * norm;
                        float den = (1.0f - falloff) * x + falloff * x * x;
                        w[i] = den > 1e-12f ? 1.0f / (den * den) : 1e24f;
                        any = true;
                    }
                    if (!any) { // an island no bone reaches: the closest bone in a straight line
                        unreached++;
                        float best = INFINITY;
                        int bi = 0;
                        for (int i = 0; i < nb; i++) {
                            const Bone* b = &a->bones[bones[i]];
                            vec3 head = mat4_mul_point(rel, b->head), tail = mat4_mul_point(rel, b->tail), dd = v3_sub(tail, head);
                            float l2 = v3_dot(dd, dd);
                            float t = l2 > 0.0f ? clampf(v3_dot(v3_sub(m->co[v], head), dd) / l2, 0.0f, 1.0f) : 0.0f;
                            float e = v3_len(v3_sub(m->co[v], v3_add(head, v3_scale(dd, t))));
                            if (e < best) best = e, bi = i;
                        }
                        w[bi] = 1.0f;
                    }
                    int np = 0;
                    for (int k = 0; k < max_influences; k++) {
                        int best = -1;
                        for (int i = 0; i < nb; i++) {
                            if (w[i] <= 0.0f) continue;
                            bool taken = false;
                            for (int q = 0; q < np && !taken; q++) taken = pick[q] == i;
                            if (!taken && (best < 0 || w[i] > w[best])) best = i;
                        }
                        if (best < 0) break;
                        pick[np++] = best;
                    }
                    float sum = 0.0f;
                    for (int q = 0; q < np; q++) sum += w[pick[q]];
                    for (int i = 0; i < nb; i++)
                        if (gi[i] >= 0 && !skin_group_locked(m, gi[i])) m->vgroups[gi[i]].w[v] = 0.0f;
                    for (int q = 0; q < np && sum > 0.0f; q++) {
                        int grp = gi[pick[q]];
                        float x = w[pick[q]] / sum;
                        if (grp >= 0 && !skin_group_locked(m, grp)) m->vgroups[grp].w[v] = x < 1e-4f ? 0.0f : x;
                    }
                }
                mesh_weights_changed(m);
                if (stats) {
                    stats->res[0] = g.n[0], stats->res[1] = g.n[1], stats->res[2] = g.n[2];
                    stats->solid = solid;
                    stats->bones = nb;
                    stats->unreached = unreached;
                }
            } else touched = 0;
            free(gi), free(w), free(pick);
        }
        free(vvox);
        if (!ok) touched = 0;
    }
    free(heap.a), free(vd), free(dist), free(g.kind), free(bones);
    if (stats) stats->seconds = tl_time_seconds() - t0;
    return touched;
}

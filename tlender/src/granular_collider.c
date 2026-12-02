// Colliders of the deformable terrain as signed distance grids (granular.h): exact distances to the triangles in a band
// around the surface (z slabs in parallel, the triangles binned per slab), the sign from the parity of the crossings
// of a vertical ray per column, and a chamfer sweep for the rest of the box. A deforming collider (a character) is
// made again every frame with a velocity per sample (the vertices' velocities at the closest point).
#include "granular_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

#define SLAB 4
#define MAX_DIM 320

void granular_collider_free(GranularCollider* c) {
    free(c->sdf);
    free(c->vel);
    c->sdf = NULL;
    c->vel = NULL;
    c->nx = c->ny = c->nz = 0;
}

float granular_collider_sample(const GranularCollider* c, vec3 l) {
    if (!c->sdf) return 1e30f;
    float gx = (l.x - c->origin.x) / c->cell, gy = (l.y - c->origin.y) / c->cell, gz = (l.z - c->origin.z) / c->cell;
    if (gx < -1.0f || gy < -1.0f || gz < -1.0f || gx > (float)c->nx || gy > (float)c->ny || gz > (float)c->nz) return 1e30f;
    float fx = floorf(gx), fy = floorf(gy), fz = floorf(gz);
    int ix = (int)fx, iy = (int)fy, iz = (int)fz;
    float tx = gx - fx, ty = gy - fy, tz = gz - fz;
#define S(a, b, e)                                                                                                     \
    c->sdf[((size_t)((e) < 0 ? 0 : ((e) >= c->nz ? c->nz - 1 : (e))) * c->ny + ((b) < 0 ? 0 : ((b) >= c->ny ? c->ny - 1 : (b)))) * c->nx + \
           ((a) < 0 ? 0 : ((a) >= c->nx ? c->nx - 1 : (a)))]
    float a0 = S(ix, iy, iz) + (S(ix + 1, iy, iz) - S(ix, iy, iz)) * tx;
    float a1 = S(ix, iy + 1, iz) + (S(ix + 1, iy + 1, iz) - S(ix, iy + 1, iz)) * tx;
    float a2 = S(ix, iy, iz + 1) + (S(ix + 1, iy, iz + 1) - S(ix, iy, iz + 1)) * tx;
    float a3 = S(ix, iy + 1, iz + 1) + (S(ix + 1, iy + 1, iz + 1) - S(ix, iy + 1, iz + 1)) * tx;
#undef S
    float b0 = a0 + (a1 - a0) * ty, b1 = a2 + (a3 - a2) * ty;
    return b0 + (b1 - b0) * tz;
}

// Closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5): barycentrics in *u *v *w
static vec3 closest_tri(vec3 p, vec3 a, vec3 b, vec3 c, float* bu, float* bv, float* bw) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        *bu = 1, *bv = 0, *bw = 0;
        return a;
    }
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        *bu = 0, *bv = 1, *bw = 0;
        return b;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        *bu = 1 - v, *bv = v, *bw = 0;
        return v3_add(a, v3_scale(ab, v));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        *bu = 0, *bv = 0, *bw = 1;
        return c;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        *bu = 1 - w, *bv = 0, *bw = w;
        return v3_add(a, v3_scale(ac, w));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        *bu = 0, *bv = 1 - w, *bw = w;
        return v3_add(b, v3_scale(v3_sub(c, b), w));
    }
    float denom = 1.0f / (va + vb + vc);
    float v = vb * denom, w = vc * denom;
    *bu = 1 - v - w, *bv = v, *bw = w;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

typedef struct SdfJob {
    GranularCollider* c;
    const vec3* pos;
    const vec3* vel;
    const uint32_t* tris;
    int ntris, band;
    int* slab_start;  // CSR of the triangles per slab
    int* slab_tris;
    int* col_start;   // CSR of the crossings per column (z values)
    float* col_z;
    int* best;        // closest triangle per sample, -1
    float* bary;      // 3 per sample
    vec3 mean_vel;
} SdfJob;

static void sdf_slab(void* arg, int s) {
    SdfJob* jb = arg;
    GranularCollider* c = jb->c;
    int z0 = s * SLAB, z1 = z0 + SLAB < c->nz ? z0 + SLAB : c->nz;
    float r = (float)jb->band * c->cell;
    for (int q = jb->slab_start[s]; q < jb->slab_start[s + 1]; q++) {
        int t = jb->slab_tris[q];
        vec3 a = jb->pos[jb->tris[t * 3]], b = jb->pos[jb->tris[t * 3 + 1]], cc = jb->pos[jb->tris[t * 3 + 2]];
        vec3 lo = v3_sub(v3_min(a, v3_min(b, cc)), v3(r, r, r)), hi = v3_add(v3_max(a, v3_max(b, cc)), v3(r, r, r));
        int ix0 = (int)ceilf((lo.x - c->origin.x) / c->cell), ix1 = (int)floorf((hi.x - c->origin.x) / c->cell);
        int iy0 = (int)ceilf((lo.y - c->origin.y) / c->cell), iy1 = (int)floorf((hi.y - c->origin.y) / c->cell);
        int iz0 = (int)ceilf((lo.z - c->origin.z) / c->cell), iz1 = (int)floorf((hi.z - c->origin.z) / c->cell);
        if (ix0 < 0) ix0 = 0;
        if (iy0 < 0) iy0 = 0;
        if (iz0 < z0) iz0 = z0;
        if (ix1 >= c->nx) ix1 = c->nx - 1;
        if (iy1 >= c->ny) iy1 = c->ny - 1;
        if (iz1 >= z1) iz1 = z1 - 1;
        for (int iz = iz0; iz <= iz1; iz++)
            for (int iy = iy0; iy <= iy1; iy++)
                for (int ix = ix0; ix <= ix1; ix++) {
                    vec3 p = v3(c->origin.x + (float)ix * c->cell, c->origin.y + (float)iy * c->cell, c->origin.z + (float)iz * c->cell);
                    float u, v, w;
                    vec3 cp = closest_tri(p, a, b, cc, &u, &v, &w);
                    float dd = v3_len(v3_sub(p, cp));
                    size_t k = ((size_t)iz * c->ny + iy) * c->nx + ix;
                    if (dd < c->sdf[k] || (dd == c->sdf[k] && t < jb->best[k])) {
                        c->sdf[k] = dd;
                        jb->best[k] = t;
                        jb->bary[k * 3] = u, jb->bary[k * 3 + 1] = v, jb->bary[k * 3 + 2] = w;
                    }
                }
    }
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

// Sign of each sample from the crossings above it in its column; returns whether the mesh looks closed (most columns
// cross it an even number of times)
static void sign_columns(void* arg, int iy) {
    SdfJob* jb = arg;
    GranularCollider* c = jb->c;
    for (int ix = 0; ix < c->nx; ix++) {
        int col = iy * c->nx + ix;
        int a = jb->col_start[col], b = jb->col_start[col + 1];
        if (b - a > 1) qsort(jb->col_z + a, (size_t)(b - a), sizeof(float), cmp_float);
        if ((b - a) & 1) continue; // open here: no sign
        int above = b - a, q = a;
        for (int iz = 0; iz < c->nz; iz++) {
            float z = c->origin.z + (float)iz * c->cell;
            while (q < b && jb->col_z[q] <= z) {
                q++;
                above--;
            }
            if (above & 1) {
                size_t k = ((size_t)iz * c->ny + iy) * c->nx + ix;
                c->sdf[k] = -c->sdf[k];
            }
        }
    }
}

bool granular_collider_build(GranularCollider* c, const vec3* pos, const vec3* vel, int nverts, const uint32_t* tris,
                             int ntris, float cell, int band) {
    granular_collider_free(c);
    if (nverts < 3 || ntris < 1 || cell <= 0.0f) return false;
    if (band < 2) band = 2;
    vec3 lo = pos[0], hi = pos[0];
    for (int i = 1; i < nverts; i++) {
        lo = v3_min(lo, pos[i]);
        hi = v3_max(hi, pos[i]);
    }
    vec3 ext = v3_sub(hi, lo);
    float m = fmaxf(ext.x, fmaxf(ext.y, ext.z));
    while (m / cell + 2.0f * (float)band + 3.0f > (float)MAX_DIM) cell *= 1.25f; // keep the grid bounded
    float pad = (float)(band + 1) * cell;
    c->cell = cell;
    c->origin = v3_sub(lo, v3(pad, pad, pad));
    c->nx = (int)ceilf((ext.x + 2.0f * pad) / cell) + 1;
    c->ny = (int)ceilf((ext.y + 2.0f * pad) / cell) + 1;
    c->nz = (int)ceilf((ext.z + 2.0f * pad) / cell) + 1;
    size_t ns = (size_t)c->nx * c->ny * c->nz;
    c->sdf = malloc(sizeof(float) * ns);
    SdfJob jb;
    memset(&jb, 0, sizeof jb);
    jb.c = c;
    jb.pos = pos;
    jb.vel = vel;
    jb.tris = tris;
    jb.ntris = ntris;
    jb.band = band;
    int nslabs = (c->nz + SLAB - 1) / SLAB, ncols = c->nx * c->ny;
    jb.slab_start = calloc((size_t)nslabs + 1, sizeof(int));
    jb.col_start = calloc((size_t)ncols + 1, sizeof(int));
    jb.best = malloc(sizeof(int) * ns);
    jb.bary = malloc(sizeof(float) * 3 * ns);
    if (!c->sdf || !jb.slab_start || !jb.col_start || !jb.best || !jb.bary) goto fail;
    for (size_t k = 0; k < ns; k++) {
        c->sdf[k] = FLT_MAX;
        jb.best[k] = -1;
    }
    // triangles per slab (their z range + the band)
    float r = (float)band * cell;
    for (int t = 0; t < ntris; t++) {
        vec3 a = pos[tris[t * 3]], b = pos[tris[t * 3 + 1]], cc = pos[tris[t * 3 + 2]];
        float zl = fminf(a.z, fminf(b.z, cc.z)) - r, zh = fmaxf(a.z, fmaxf(b.z, cc.z)) + r;
        int s0 = (int)floorf((zl - c->origin.z) / cell) / SLAB, s1 = (int)floorf((zh - c->origin.z) / cell) / SLAB;
        if (s0 < 0) s0 = 0;
        if (s1 >= nslabs) s1 = nslabs - 1;
        for (int s = s0; s <= s1; s++) jb.slab_start[s + 1]++;
    }
    for (int s = 0; s < nslabs; s++) jb.slab_start[s + 1] += jb.slab_start[s];
    jb.slab_tris = malloc(sizeof(int) * (size_t)(jb.slab_start[nslabs] + 1));
    if (!jb.slab_tris) goto fail;
    {
        int* cur = malloc(sizeof(int) * (size_t)nslabs);
        if (!cur) goto fail;
        memcpy(cur, jb.slab_start, sizeof(int) * (size_t)nslabs);
        for (int t = 0; t < ntris; t++) {
            vec3 a = pos[tris[t * 3]], b = pos[tris[t * 3 + 1]], cc = pos[tris[t * 3 + 2]];
            float zl = fminf(a.z, fminf(b.z, cc.z)) - r, zh = fmaxf(a.z, fmaxf(b.z, cc.z)) + r;
            int s0 = (int)floorf((zl - c->origin.z) / cell) / SLAB, s1 = (int)floorf((zh - c->origin.z) / cell) / SLAB;
            if (s0 < 0) s0 = 0;
            if (s1 >= nslabs) s1 = nslabs - 1;
            for (int s = s0; s <= s1; s++) jb.slab_tris[cur[s]++] = t;
        }
        free(cur);
    }
    tl_parallel_for(nslabs, sdf_slab, &jb);
    // crossings of a vertical ray per column (slightly off the lattice so it doesn't run along an edge)
    {
        float ox = 0.0137f * cell, oy = 0.0071f * cell;
        memset(jb.col_start, 0, sizeof(int) * ((size_t)ncols + 1));
        for (int pass = 0; pass < 2; pass++) {
            int* cur = NULL;
            if (pass == 1) {
                for (int q = 0; q < ncols; q++) jb.col_start[q + 1] += jb.col_start[q];
                jb.col_z = malloc(sizeof(float) * (size_t)(jb.col_start[ncols] + 1));
                cur = malloc(sizeof(int) * (size_t)ncols);
                if (!jb.col_z || !cur) {
                    free(cur);
                    goto fail;
                }
                memcpy(cur, jb.col_start, sizeof(int) * (size_t)ncols);
            }
            for (int t = 0; t < ntris; t++) {
                vec3 a = pos[tris[t * 3]], b = pos[tris[t * 3 + 1]], cc = pos[tris[t * 3 + 2]];
                float xl = fminf(a.x, fminf(b.x, cc.x)), xh = fmaxf(a.x, fmaxf(b.x, cc.x));
                float yl = fminf(a.y, fminf(b.y, cc.y)), yh = fmaxf(a.y, fmaxf(b.y, cc.y));
                int ix0 = (int)ceilf((xl - c->origin.x - ox) / cell), ix1 = (int)floorf((xh - c->origin.x - ox) / cell);
                int iy0 = (int)ceilf((yl - c->origin.y - oy) / cell), iy1 = (int)floorf((yh - c->origin.y - oy) / cell);
                float det = (b.x - a.x) * (cc.y - a.y) - (cc.x - a.x) * (b.y - a.y);
                if (fabsf(det) < 1e-20f) continue;
                for (int iy = iy0 < 0 ? 0 : iy0; iy <= iy1 && iy < c->ny; iy++)
                    for (int ix = ix0 < 0 ? 0 : ix0; ix <= ix1 && ix < c->nx; ix++) {
                        float px = c->origin.x + (float)ix * cell + ox, py = c->origin.y + (float)iy * cell + oy;
                        float l1 = ((b.x - px) * (cc.y - py) - (cc.x - px) * (b.y - py)) / det;
                        float l2 = ((cc.x - px) * (a.y - py) - (a.x - px) * (cc.y - py)) / det;
                        float l3 = 1.0f - l1 - l2;
                        if (l1 < 0.0f || l2 < 0.0f || l3 < 0.0f) continue;
                        int col = iy * c->nx + ix;
                        if (pass == 0) jb.col_start[col + 1]++;
                        else jb.col_z[cur[col]++] = l1 * a.z + l2 * b.z + l3 * cc.z;
                    }
            }
            free(cur);
        }
    }
    // far from the surface: the band's edge distance (the chamfer sweep below makes it grow)
    for (size_t k = 0; k < ns; k++)
        if (c->sdf[k] == FLT_MAX) c->sdf[k] = 1e10f;
    tl_parallel_for(c->ny, sign_columns, &jb);
    // chamfer sweeps (26 neighbors) on |d|, sign kept: distances keep growing away from the band
    {
        const float w1 = cell, w2 = cell * 1.41421356f, w3 = cell * 1.7320508f;
        for (int pass = 0; pass < 2; pass++) {
            int dir = pass == 0 ? 1 : -1;
            for (int iz0 = 0; iz0 < c->nz; iz0++) {
                int iz = pass == 0 ? iz0 : c->nz - 1 - iz0;
                for (int iy0 = 0; iy0 < c->ny; iy0++) {
                    int iy = pass == 0 ? iy0 : c->ny - 1 - iy0;
                    for (int ix0 = 0; ix0 < c->nx; ix0++) {
                        int ix = pass == 0 ? ix0 : c->nx - 1 - ix0;
                        size_t k = ((size_t)iz * c->ny + iy) * c->nx + ix;
                        float d0 = c->sdf[k], a0 = fabsf(d0);
                        if (a0 <= (float)band * cell) continue;
                        float best = a0;
                        for (int dz = -1; dz <= 0; dz++)
                            for (int dy = -1; dy <= 1; dy++)
                                for (int dx = -1; dx <= 1; dx++) {
                                    if (dz == 0 && (dy > 0 || (dy == 0 && dx >= 0))) continue; // the half already swept
                                    int nx = ix + dx * dir, ny = iy + dy * dir, nz = iz + dz * dir;
                                    if (nx < 0 || ny < 0 || nz < 0 || nx >= c->nx || ny >= c->ny || nz >= c->nz) continue;
                                    float nd = c->sdf[((size_t)nz * c->ny + ny) * c->nx + nx];
                                    if ((nd < 0.0f) != (d0 < 0.0f)) continue;
                                    int o = (dx != 0) + (dy != 0) + (dz != 0);
                                    float cand = fabsf(nd) + (o == 1 ? w1 : (o == 2 ? w2 : w3));
                                    if (cand < best) best = cand;
                                }
                        c->sdf[k] = d0 < 0.0f ? -best : best;
                    }
                }
            }
        }
    }
    if (vel) {
        c->vel = malloc(sizeof(float) * 3 * ns);
        if (!c->vel) goto fail;
        vec3 mean = v3_zero();
        for (int i = 0; i < nverts; i++) mean = v3_add(mean, vel[i]);
        mean = v3_scale(mean, 1.0f / (float)nverts);
        for (size_t k = 0; k < ns; k++) {
            vec3 v = mean;
            int t = jb.best[k];
            if (t >= 0) {
                const float* b = jb.bary + k * 3;
                v = v3_add(v3_add(v3_scale(vel[tris[t * 3]], b[0]), v3_scale(vel[tris[t * 3 + 1]], b[1])),
                           v3_scale(vel[tris[t * 3 + 2]], b[2]));
            }
            c->vel[k * 3] = v.x, c->vel[k * 3 + 1] = v.y, c->vel[k * 3 + 2] = v.z;
        }
    }
    free(jb.slab_start);
    free(jb.slab_tris);
    free(jb.col_start);
    free(jb.col_z);
    free(jb.best);
    free(jb.bary);
    return true;
fail:
    free(jb.slab_start);
    free(jb.slab_tris);
    free(jb.col_start);
    free(jb.col_z);
    free(jb.best);
    free(jb.bary);
    granular_collider_free(c);
    return false;
}

#include "shape_spheres.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

// Squared distance from p to triangle abc (Ericson's closest point, Real-Time Collision Detection 5.1.5)
static float tri_dist2(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    vec3 q;
    if (d1 <= 0.0f && d2 <= 0.0f) q = a;
    else {
        vec3 bp = v3_sub(p, b);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) q = b;
        else {
            float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) q = v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
            else {
                vec3 cp = v3_sub(p, c);
                float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
                if (d6 >= 0.0f && d5 <= d6) q = c;
                else {
                    float vb = d5 * d2 - d1 * d6;
                    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) q = v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
                    else {
                        float va = d3 * d6 - d5 * d4;
                        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
                            q = v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
                        else {
                            float den = 1.0f / (va + vb + vc);
                            q = v3_add(a, v3_add(v3_scale(ab, vb * den), v3_scale(ac, vc * den)));
                        }
                    }
                }
            }
        }
    }
    vec3 d = v3_sub(p, q);
    return v3_dot(d, d);
}

// Crossings of the ray from p along +axis with the triangles (the projection on the other two axes contains p)
static int crossings(const vec3* t, int nt, vec3 p, int axis) {
    int u = (axis + 1) % 3, w = (axis + 2) % 3, n = 0;
    for (int i = 0; i < nt; i++) {
        const float* a = &t[i * 3].x;
        const float* b = &t[i * 3 + 1].x;
        const float* c = &t[i * 3 + 2].x;
        const float* q = &p.x;
        float au = a[u] - q[u], aw = a[w] - q[w], bu = b[u] - q[u], bw = b[w] - q[w], cu = c[u] - q[u], cw = c[w] - q[w];
        float w0 = bu * cw - bw * cu, w1 = cu * aw - cw * au, w2 = au * bw - aw * bu;
        if (!((w0 > 0 && w1 > 0 && w2 > 0) || (w0 < 0 && w1 < 0 && w2 < 0))) continue;
        float sum = w0 + w1 + w2;
        float x = (w0 * a[axis] + w1 * b[axis] + w2 * c[axis]) / sum;
        if (x > q[axis]) n++;
    }
    return n;
}

typedef struct VoxJob {
    const vec3* t;
    int nt;
    int nx, ny, nz;
    vec3 lo;
    float h;
    uint8_t* inside;
    float* dist;
} VoxJob;

static void vox_slice(void* arg, int z) {
    VoxJob* j = arg;
    for (int y = 0; y < j->ny; y++)
        for (int x = 0; x < j->nx; x++) {
            size_t i = ((size_t)z * j->ny + y) * j->nx + x;
            vec3 p = v3(j->lo.x + (x + 0.5f) * j->h, j->lo.y + (y + 0.5f) * j->h, j->lo.z + (z + 0.5f) * j->h);
            // nudged off the grid so rays don't run along the mesh's edges
            vec3 q = v3(p.x + j->h * 1e-3f, p.y + j->h * 1.7e-3f, p.z + j->h * 2.3e-3f);
            int votes = (crossings(j->t, j->nt, q, 0) & 1) + (crossings(j->t, j->nt, q, 1) & 1) + (crossings(j->t, j->nt, q, 2) & 1);
            j->inside[i] = votes >= 2;
            float d2 = FLT_MAX;
            for (int k = 0; k < j->nt; k++) {
                float d = tri_dist2(p, j->t[k * 3], j->t[k * 3 + 1], j->t[k * 3 + 2]);
                if (d < d2) d2 = d;
            }
            j->dist[i] = sqrtf(d2);
        }
}

bool shape_spheres_build(const vec3* tris, int ntris, int max_spheres, int res, ShapeSpheres* out) {
    memset(out, 0, sizeof *out);
    if (max_spheres < 1) max_spheres = 1;
    if (max_spheres > SHAPE_MAX_SPHERES) max_spheres = SHAPE_MAX_SPHERES;
    if (res < 4) res = 4;
    if (res > 64) res = 64;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < ntris * 3; i++) {
        lo = v3_min(lo, tris[i]);
        hi = v3_max(hi, tris[i]);
    }
    if (ntris <= 0 || !(hi.x >= lo.x)) {
        out->count = 1;
        out->s[0][3] = out->bound = out->vol_radius = 0.05f;
        out->coverage = 1.0f;
        return false;
    }
    vec3 ext = v3_sub(hi, lo);
    float longest = fmaxf(ext.x, fmaxf(ext.y, ext.z));
    if (!(longest > 0.0f)) longest = 1e-3f;
    float h = longest / (float)res;
    lo = v3_sub(lo, v3(h, h, h)); // one voxel of margin on each side
    int nx = (int)ceilf(ext.x / h) + 2, ny = (int)ceilf(ext.y / h) + 2, nz = (int)ceilf(ext.z / h) + 2;
    size_t nv = (size_t)nx * ny * nz;
    uint8_t* inside = calloc(nv, 1);
    uint8_t* covered = calloc(nv, 1);
    float* dist = malloc(sizeof *dist * nv);
    if (!inside || !covered || !dist) {
        free(inside), free(covered), free(dist);
        return false;
    }
    VoxJob job = { tris, ntris, nx, ny, nz, lo, h, inside, dist };
    tl_parallel_for(nz, vox_slice, &job);
    size_t ninside = 0;
    for (size_t i = 0; i < nv; i++) ninside += inside[i];
    if (ninside > 0) {
        // Greedy cover: among the deepest uncovered inside voxels and a sample of the others, the sphere (as large as
        // fits there, + half a voxel to reach the surface) that covers the most uncovered inside voxels.
        size_t* cand = malloc(sizeof *cand * ninside);
        while (cand && out->count < max_spheres) {
            size_t nc = 0;
            for (size_t i = 0; i < nv; i++)
                if (inside[i] && !covered[i]) cand[nc++] = i;
            if (nc == 0) break;
            // the 64 deepest first (partial selection), then 64 spread over the rest
            enum { DEEP = 64, SPREAD = 64 };
            size_t ndeep = nc < DEEP ? nc : DEEP;
            for (size_t a = 0; a < ndeep; a++) {
                size_t m = a;
                for (size_t b = a + 1; b < nc; b++)
                    if (dist[cand[b]] > dist[cand[m]]) m = b;
                size_t t = cand[a];
                cand[a] = cand[m];
                cand[m] = t;
            }
            size_t ntry = ndeep;
            if (nc > ndeep)
                for (size_t k = 0; k < SPREAD; k++) cand[ntry++] = cand[ndeep + (nc - ndeep) * k / SPREAD];
            size_t best = SIZE_MAX;
            long best_gain = 0;
            for (size_t q = 0; q < ntry; q++) {
                size_t ci = cand[q];
                int cx = (int)(ci % nx), cy = (int)((ci / nx) % ny), cz = (int)(ci / ((size_t)nx * ny));
                float r = dist[ci] + 0.5f * h;
                int rv = (int)ceilf(r / h);
                long gain = 0;
                for (int z = cz - rv; z <= cz + rv; z++)
                    for (int y = cy - rv; y <= cy + rv; y++)
                        for (int x = cx - rv; x <= cx + rv; x++) {
                            if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) continue;
                            size_t vi = ((size_t)z * ny + y) * nx + x;
                            if (!inside[vi] || covered[vi]) continue;
                            float dx = (float)(x - cx) * h, dy = (float)(y - cy) * h, dz = (float)(z - cz) * h;
                            if (dx * dx + dy * dy + dz * dz <= r * r) gain++;
                        }
                if (gain > best_gain) best_gain = gain, best = ci;
            }
            if (best == SIZE_MAX) break;
            float bd = dist[best];
            int bx = (int)(best % nx), by = (int)((best / nx) % ny), bz = (int)(best / ((size_t)nx * ny));
            vec3 c = v3(lo.x + (bx + 0.5f) * h, lo.y + (by + 0.5f) * h, lo.z + (bz + 0.5f) * h);
            float r = bd + 0.5f * h;
            float* s = out->s[out->count++];
            s[0] = c.x, s[1] = c.y, s[2] = c.z, s[3] = r;
            int rv = (int)ceilf(r / h) + 1;
            for (int z = bz - rv; z <= bz + rv; z++)
                for (int y = by - rv; y <= by + rv; y++)
                    for (int x = bx - rv; x <= bx + rv; x++) {
                        if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) continue;
                        vec3 p = v3(lo.x + (x + 0.5f) * h, lo.y + (y + 0.5f) * h, lo.z + (z + 0.5f) * h);
                        if (v3_len(v3_sub(p, c)) <= r) covered[((size_t)z * ny + y) * nx + x] = 1;
                    }
        }
        free(cand);
        size_t cov = 0;
        for (size_t i = 0; i < nv; i++) cov += inside[i] && covered[i];
        out->coverage = (float)cov / (float)ninside;
        out->vol_radius = cbrtf((float)ninside * h * h * h * 3.0f / (4.0f * 3.14159265f));
    } else {
        // no inside: one-voxel spheres over the surface, farthest-point sampling of the triangles' points
        int np = ntris * 4;
        vec3* pts = malloc(sizeof *pts * (size_t)np);
        float* md = malloc(sizeof *md * (size_t)np);
        if (pts && md) {
            for (int i = 0; i < ntris; i++) {
                pts[i * 4] = tris[i * 3], pts[i * 4 + 1] = tris[i * 3 + 1], pts[i * 4 + 2] = tris[i * 3 + 2];
                pts[i * 4 + 3] = v3_scale(v3_add(v3_add(tris[i * 3], tris[i * 3 + 1]), tris[i * 3 + 2]), 1.0f / 3.0f);
            }
            for (int i = 0; i < np; i++) md[i] = FLT_MAX;
            int pick = 0;
            float r = fmaxf(h, longest / (2.0f * (float)max_spheres));
            while (out->count < max_spheres) {
                float* s = out->s[out->count++];
                s[0] = pts[pick].x, s[1] = pts[pick].y, s[2] = pts[pick].z, s[3] = r;
                float far = -1.0f;
                for (int i = 0; i < np; i++) {
                    float d = v3_len(v3_sub(pts[i], pts[pick]));
                    if (d < md[i]) md[i] = d;
                }
                int next = -1;
                for (int i = 0; i < np; i++)
                    if (md[i] > far) far = md[i], next = i;
                if (next < 0 || far <= r * 0.5f) break;
                pick = next;
            }
        }
        free(pts);
        free(md);
        out->coverage = 1.0f;
        out->vol_radius = h;
    }
    free(inside);
    free(covered);
    free(dist);
    // bounds around the origin (the particle's center)
    for (int k = 0; k < out->count; k++) {
        float b = v3_len(v3(out->s[k][0], out->s[k][1], out->s[k][2])) + out->s[k][3];
        if (b > out->bound) out->bound = b;
    }
    // quality: the mesh's surface points against the union's surface
    double sum = 0.0;
    float worst = 0.0f;
    int n = 0;
    for (int i = 0; i < ntris; i++)
        for (int k = 0; k < 4; k++) {
            vec3 p = k < 3 ? tris[i * 3 + k] : v3_scale(v3_add(v3_add(tris[i * 3], tris[i * 3 + 1]), tris[i * 3 + 2]), 1.0f / 3.0f);
            float d = FLT_MAX;
            for (int s = 0; s < out->count; s++) {
                float e = v3_len(v3_sub(p, v3(out->s[s][0], out->s[s][1], out->s[s][2]))) - out->s[s][3];
                if (e < d) d = e;
            }
            float a = fabsf(d);
            sum += a;
            if (a > worst) worst = a;
            n++;
        }
    float b = out->bound > 0.0f ? out->bound : 1.0f;
    out->err_mean = n ? (float)(sum / n) / b : 0.0f;
    out->err_max = worst / b;
    return true;
}
